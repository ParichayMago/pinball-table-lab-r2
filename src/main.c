/* Pinball Table Lab: place the ball, drag bumpers, aim and launch a shot. */
#include <gtk/gtk.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "shot.h"

#define PI 3.14159265358979323846

#define DEFAULT_TABLE "fixtures/table.json"

#define VIEW_MARGIN 24.0    /* px around the table; room for a drained ball below it */
#define WALL_WIDTH 4.0      /* mm, drawn outside the playfield */

/* The aim handle sits AIM_GAP beyond the ball's edge at zero speed and moves
 * AIM_SCALE mm further out per mm/s. */
#define AIM_GAP 8.0
#define AIM_SCALE 0.05
#define HANDLE_RADIUS 5.0   /* mm */
#define PICK_SLOP 6.0       /* px of forgiveness around small targets */

/* The shot is kept at the precision the spin buttons display, so the numbers
 * on screen always reproduce it. Dragging the handle uses coarser speed steps. */
#define ANGLE_STEP 0.1
#define SPEED_STEP 1.0
#define DRAG_SPEED_STEP 5.0

#define FLASH_SECONDS 0.2

#define MARK_RADIUS 9.0     /* px: numbered bumper-hit marks stay readable at any zoom */
#define MARK_FONT 11.0

/* The saved shot is drawn under the latest shot's line, wider and with larger
 * marks, so it still shows wherever that shot ran along the same path. */
#define LINE_WIDTH 1.6          /* mm */
#define SAVED_LINE_WIDTH 3.2
#define SAVED_MARK_RADIUS 11.5  /* px */

/* Where a replay leaves the saved line: a diamond on the spot, wide enough to
 * leave a hit mark inside it readable, and a ring around the bumper behind it. */
#define PARTING_SIZE 18.0       /* px, centre to corner */
#define PARTING_RING_GAP 4.5    /* mm outside the bumper: clear of the hover ring */
#define PARTING_ARROW_HEAD 9.0  /* px */

#define TAG_HEIGHT 18.0     /* px: the name tags on the shot lines */
#define TAG_PAD 6.0
#define TAG_FONT 11.0
#define TAG_GAP 5.0         /* between a tag and the ball or line end it names */
#define MAX_TAGS 3

#define NO_SHOT_TEXT "No shot yet."
#define NO_EARLIER_SHOT_TEXT "No earlier shot."
#define NO_SAVED_SHOT_TEXT "No saved shot."

/* Each shot line's colour, shared by the line, its hit marks and its tag, and
 * the dark ink for text on that colour. */
static const double LATEST_RGB[3] = {0.30, 0.79, 0.94}, LATEST_INK[3] = {0.02, 0.10, 0.17};
static const double BEFORE_RGB[3] = {0.80, 0.56, 0.98}, BEFORE_INK[3] = {0.12, 0.04, 0.20};
static const double SAVED_RGB[3] = {0.45, 0.90, 0.42}, SAVED_INK[3] = {0.03, 0.15, 0.03};

typedef enum { PICK_NONE, PICK_AIM, PICK_BALL, PICK_BUMPER } Pick;

typedef struct {
    Table table;
    Table loaded;           /* as read from the fixture, for "Restore table" */
    Sim sim;
    Prediction preview;
    ShotLine latest;        /* the shot in play, or the last one played */
    ShotLine before;        /* the shot before it, kept to compare */
    ShotLine saved;         /* a shot kept to play back beside later ones; empty if none */
    int shots;              /* launches so far */
    int latest_shot, before_shot, saved_shot;  /* which launch each line is; 0 without a line */
    Bumper launch_bumpers[MAX_BUMPERS];  /* where the bumpers stood as the latest shot left */
    Bumper saved_bumpers[MAX_BUMPERS];   /* the same for the saved shot */
    ShotInputs latest_inputs, saved_inputs;  /* what went into each, to play it again */
    gboolean replaying;     /* the shot in play is the saved shot, played again */
    ShotInputs replay_inputs;  /* what that shot is being played from */
    int latest_replays;     /* the saved shot the latest shot played again; 0 if it did not */
    gboolean held[MAX_FLIPPERS];  /* the flipper keys; they work the flippers except in a replay */
    gboolean parted;        /* the latest shot, a replay, has left the saved line... */
    Parting parting;        /* ...here; first is the saved shot, second the replay */

    Pick drag, hover;
    int drag_index, hover_index;
    double grab_dx, grab_dy; /* dragged object's position minus the pointer's */

    double scale, ox, oy;    /* table mm -> canvas px */

    GtkWidget *window, *canvas, *angle_spin, *speed_spin, *preview_label, *last_label,
        *before_label, *saved_label, *parting_label, *latest_heading, *before_heading,
        *save_button, *replay_button, *forget_button, *putback_button, *restore_button;
    gboolean syncing;        /* spin buttons are being set from the model */
    guint tick_id;
    gint64 last_frame;
    double backlog;          /* seconds of simulation still owed */
    guint32 launch_release_time;

    gboolean trace;
    double traced_scale, traced_x, traced_y;
    int traced_latest, traced_before;
    char traced_tags[200];
} App;

static void trace(App *a, const char *fmt, ...) G_GNUC_PRINTF(2, 3);

static void trace(App *a, const char *fmt, ...)
{
    if (!a->trace)
        return;
    va_list ap;
    va_start(ap, fmt);
    vprintf(fmt, ap);
    va_end(ap);
    putchar('\n');
    fflush(stdout);
}

/* ---- model helpers ---------------------------------------------------- */

static void aim_handle(const App *a, double *hx, double *hy)
{
    const Table *t = &a->table;
    double angle = t->shot.angle_deg * PI / 180.0;
    double reach = t->ball_r + AIM_GAP + t->shot.speed * AIM_SCALE;
    *hx = t->ball_x + sin(angle) * reach;
    *hy = t->ball_y - cos(angle) * reach;
}

static const char *plural(int n)
{
    return n == 1 ? "" : "s";
}

static void describe_hits(char *buf, size_t len, int hits)
{
    if (hits == 0)
        g_snprintf(buf, len, "no bumper hits");
    else
        g_snprintf(buf, len, "%d bumper hit%s", hits, plural(hits));
}

/* Recomputes the preview and redraws. Call after anything on the table moved. */
static void refresh(App *a)
{
    predict_shot(&a->table, &a->preview);

    char hits[48], text[160];
    describe_hits(hits, sizeof hits, a->preview.hits);
    hits[0] = g_ascii_toupper(hits[0]);
    if (a->preview.drained)
        g_snprintf(text, sizeof text, "%s, drains after %.2f\302\240s.", hits, a->preview.duration);
    else
        g_snprintf(text, sizeof text, "%s, still in play after %.0f\302\240s.", hits, PREDICT_SECONDS);
    gtk_label_set_text(GTK_LABEL(a->preview_label), text);
    gtk_widget_queue_draw(a->canvas);
}

/* Tells a test driver what the preview now shows: its outcome, then each
 * numbered hit mark. */
static void trace_preview(App *a)
{
    if (!a->trace)
        return;
    const Prediction *p = &a->preview;
    trace(a, "preview hits=%d marks=%d %s t=%.3f", p->hits, p->line.n_hits,
          p->drained ? "drained" : "in-play", p->duration);
    for (int i = 0; i < p->line.n_hits; i++) {
        const LineHit *hit = &p->line.hits[i];
        trace(a, "preview-hit number=%d bumper=%d x=%.2f y=%.2f", hit->number, hit->bumper,
              hit->at.x, hit->at.y);
    }
}

static void update_parting_controls(App *a);

/* The layout or the shot changed. A resting ball follows its start position.
 * Lines of earlier shots stay, to compare against the new preview. */
static void edited(App *a)
{
    if (!a->sim.in_play)
        sim_reset(&a->sim);
    update_parting_controls(a);
    refresh(a);
}

static void sync_spins(App *a)
{
    a->syncing = TRUE;
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->angle_spin), a->table.shot.angle_deg);
    gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->speed_spin), a->table.shot.speed);
    a->syncing = FALSE;
}

static void set_shot(App *a, double angle_deg, double speed)
{
    angle_deg = round(angle_deg / ANGLE_STEP) * ANGLE_STEP;
    if (angle_deg <= -180.0)
        angle_deg += 360.0;
    speed = round(speed / SPEED_STEP) * SPEED_STEP;
    a->table.shot.angle_deg = angle_deg;
    a->table.shot.speed = CLAMP(speed, 0.0, SHOT_MAX_SPEED);
    sync_spins(a);
    edited(a);
}

static gboolean has_saved(const App *a)
{
    return a->saved.n_points >= 2;
}

/* A finished shot that is not the saved one already. */
static gboolean can_save(const App *a)
{
    return !a->sim.in_play && a->latest.n_points >= 2 && a->latest_shot != a->saved_shot;
}

static void set_heading(GtkWidget *label, const char *text)
{
    char *markup = g_markup_printf_escaped("<b>%s</b>", text);
    gtk_label_set_markup(GTK_LABEL(label), markup);
    g_free(markup);
}

/* The latest shot is the saved shot played again, and that shot is still the
 * one saved. */
static gboolean latest_is_replay(const App *a)
{
    return a->latest_replays && a->latest_replays == a->saved_shot;
}

/* The replay on the table has left the saved line, at a->parting. */
static gboolean shows_parting(const App *a)
{
    return a->parted && latest_is_replay(a);
}

/* The bumper ringed for parting the replay from the saved line, if it is not
 * where it stood for the saved shot. */
static gboolean ringed_bumper_moved(const App *a, int *index)
{
    int i = a->parting.bumper;
    if (!shows_parting(a) || i < 0 || i >= a->table.n_bumpers)
        return FALSE;
    *index = i;
    return a->table.bumpers[i].x != a->saved_bumpers[i].x ||
           a->table.bumpers[i].y != a->saved_bumpers[i].y;
}

/* Whether that bumper can go back to exactly where it stood for the saved
 * shot: nothing placed since, another bumper or the ball, is in the way. */
static gboolean can_put_back(const App *a, int *index)
{
    if (!ringed_bumper_moved(a, index))
        return FALSE;
    Bumper was = a->saved_bumpers[*index];
    Table trial = a->table;
    return table_place_bumper(&trial, *index, was.x, was.y) &&
           trial.bumpers[*index].x == was.x && trial.bumpers[*index].y == was.y;
}

/* Under a replay's result: whether it has left the saved line, and where, and
 * the button that puts the ringed bumper back. Call when a replay starts,
 * parts or ends, and whenever the layout changes. */
static void update_parting_controls(App *a)
{
    int index;
    gboolean moved = ringed_bumper_moved(a, &index), free = can_put_back(a, &index);
    gtk_widget_set_visible(a->putback_button, moved);
    gtk_widget_set_sensitive(a->putback_button, free);
    if (!latest_is_replay(a)) {
        gtk_widget_hide(a->parting_label);
        return;
    }
    static const char *const why[] = {
        [STRUCK_NEITHER] = ".",
        [STRUCK_FIRST] = ", where the saved shot struck the ringed bumper.",
        [STRUCK_SECOND] = ", where it struck the ringed bumper and the saved shot did not.",
        [STRUCK_BOTH] = ", where it struck the ringed bumper at another spot than the saved shot.",
    };
    char text[280];
    if (a->parted)
        g_snprintf(text, sizeof text,
                   "Left the green line after %.2f\302\240s, at the diamond mark%s%s",
                   a->parting.step * SIM_DT, why[a->parting.struck],
                   moved && !free ? " It cannot be put back: its old place is taken." : "");
    else
        g_snprintf(text, sizeof text, "%s",
                   a->sim.in_play ? "On the green line so far." : "Stayed on the green line.");
    gtk_label_set_text(GTK_LABEL(a->parting_label), text);
    gtk_widget_show(a->parting_label);
}

/* Call after every step of a replay: notes where it leaves the saved line. */
static void find_parting(App *a)
{
    if (a->parted || !latest_is_replay(a) ||
        !shotline_parting(&a->saved, &a->latest, &a->parting))
        return;
    a->parted = TRUE;
    static const char *const struck[] = {"neither", "saved", "replay", "both"};
    trace(a, "parting t=%.3f x=%.2f y=%.2f bumper=%d struck=%s", a->parting.step * SIM_DT,
          a->parting.at.x, a->parting.at.y, a->parting.bumper, struck[a->parting.struck]);
    update_parting_controls(a);
}

/* Call after a shot is launched, ended, saved, forgotten or wiped. The latest
 * shot, or the one before, is drawn once, in green, while it is also the saved
 * shot; its heading then points at that line. */
static void update_saved_controls(App *a)
{
    update_parting_controls(a);
    gtk_widget_set_sensitive(a->save_button, can_save(a));
    gtk_widget_set_sensitive(a->replay_button, has_saved(a));
    gtk_widget_set_sensitive(a->forget_button, has_saved(a));
    set_heading(a->latest_heading, a->latest_shot && a->latest_shot == a->saved_shot
                                       ? "Latest shot (saved: green line)"
                                       : latest_is_replay(a)
                                             ? "Latest shot (replay of saved: blue line)"
                                             : "Latest shot (blue line)");
    set_heading(a->before_heading, a->before_shot && a->before_shot == a->saved_shot
                                       ? "Shot before (saved: green line)"
                                       : "Shot before (violet line)");
}

static void finish_shot(App *a, gboolean drained)
{
    char hits[48], text[160];
    describe_hits(hits, sizeof hits, a->sim.hits);
    g_snprintf(text, sizeof text, "%s after %.2f\302\240s with %s.", drained ? "Drained" : "Stopped",
               sim_time(&a->sim), hits);
    gtk_label_set_text(GTK_LABEL(a->last_label), text);
    trace(a, "end %s t=%.3f hits=%d", drained ? "drained" : "stopped", sim_time(&a->sim),
          a->sim.hits);
    sim_reset(&a->sim);
    if (a->replaying) {
        if (!a->parted && latest_is_replay(a))
            trace(a, "parting none");
        /* The flippers go back to the keys. */
        a->replaying = FALSE;
        for (int i = 0; i < a->table.n_flippers; i++)
            a->sim.pressed[i] = a->held[i];
    }
    update_saved_controls(a);
    gtk_widget_queue_draw(a->canvas);
}

/* Wipes the latest shot and the one before. A saved shot stays until it is
 * forgotten or another is saved over it. */
static void clear_lines(App *a)
{
    shotline_clear(&a->latest);
    shotline_clear(&a->before);
    a->latest_shot = a->before_shot = a->latest_replays = 0;
    a->parted = FALSE;
    gtk_label_set_text(GTK_LABEL(a->last_label), NO_SHOT_TEXT);
    gtk_label_set_text(GTK_LABEL(a->before_label), NO_EARLIER_SHOT_TEXT);
    update_saved_controls(a);
    gtk_widget_queue_draw(a->canvas);
}

static gboolean busy(const App *a)
{
    if (a->sim.in_play)
        return TRUE;
    for (int i = 0; i < a->table.n_flippers; i++)
        if (a->sim.pressed[i] || a->sim.lift[i] > 0)
            return TRUE;
    return FALSE;
}

static void step(App *a)
{
    gboolean was_in_play = a->sim.in_play;
    if (was_in_play) {
        if (a->replaying)
            inputs_apply(&a->replay_inputs, &a->sim);
        inputs_record(&a->latest_inputs, &a->sim);
    }
    sim_step(&a->sim);
    if (!was_in_play)
        return;
    int marked = a->latest.hits_seen;
    shotline_record(&a->latest, &a->sim);
    for (int i = a->latest.n_hits - (a->latest.hits_seen - marked); i < a->latest.n_hits; i++) {
        const LineHit *hit = &a->latest.hits[i];
        trace(a, "hit number=%d bumper=%d x=%.2f y=%.2f t=%.3f", hit->number, hit->bumper,
              hit->at.x, hit->at.y, sim_time(&a->sim));
    }
    if (a->replaying)
        find_parting(a);
    if (!a->sim.in_play)
        finish_shot(a, TRUE);
}

static gboolean on_tick(GtkWidget *widget, GdkFrameClock *clock, gpointer data)
{
    App *a = data;
    (void)widget;
    gint64 now = gdk_frame_clock_get_frame_time(clock);
    double elapsed = a->last_frame ? (now - a->last_frame) / 1e6 : 0;
    a->last_frame = now;
    /* After a stall, slow down rather than leap ahead. */
    a->backlog += MIN(elapsed, 0.05);
    while (a->backlog >= SIM_DT) {
        a->backlog -= SIM_DT;
        step(a);
    }
    gtk_widget_queue_draw(a->canvas);
    if (busy(a))
        return G_SOURCE_CONTINUE;
    a->tick_id = 0;
    return G_SOURCE_REMOVE;
}

static void start_ticking(App *a)
{
    if (a->tick_id)
        return;
    a->last_frame = 0;
    a->backlog = 0;
    a->tick_id = gtk_widget_add_tick_callback(a->canvas, on_tick, a, NULL);
}

/* ---- actions ---------------------------------------------------------- */

static void set_cursor(App *a, const char *name)
{
    GdkWindow *win = gtk_widget_get_window(a->canvas);
    if (!win)
        return;
    GdkCursor *cursor = name ? gdk_cursor_new_from_name(gdk_window_get_display(win), name) : NULL;
    gdk_window_set_cursor(win, cursor);
    if (cursor)
        g_object_unref(cursor);
}

/* Plays a shot: the table's own from the ball's start, or with `replay` the
 * saved shot once more. A replay is a shot like any other, played on the table
 * as it is now, but it leaves from where the saved shot left, aimed as that
 * was, and the flippers do what they did then instead of answering the keys.
 * On an unchanged table it retraces the saved line; where it leaves that line
 * is what the layout's changes did to the shot. */
static void play(App *a, gboolean replay)
{
    if (a->drag == PICK_BALL || a->drag == PICK_AIM)
        a->drag = PICK_NONE;
    a->hover = PICK_NONE;
    set_cursor(a, NULL);
    if (a->sim.in_play)
        finish_shot(a, FALSE);
    if (a->latest.n_points >= 2) {
        /* The shot just played becomes the one to compare the new shot with. */
        a->before = a->latest;
        a->before_shot = a->latest_shot;
        gtk_label_set_text(GTK_LABEL(a->before_label),
                           gtk_label_get_text(GTK_LABEL(a->last_label)));
    }
    gtk_label_set_text(GTK_LABEL(a->last_label), "In play\342\200\246");
    const Shot *shot = &a->table.shot;
    a->replaying = replay;
    if (replay) {
        a->replay_inputs = a->saved_inputs;
        shot = &a->replay_inputs.shot;
        inputs_launch(&a->replay_inputs, &a->sim);
        trace(a, "replay saved=%d", a->saved_shot);
    } else {
        sim_launch(&a->sim);
    }
    inputs_start(&a->latest_inputs, &a->sim, shot);
    shotline_start(&a->latest, &a->sim);
    a->latest_shot = ++a->shots;
    a->latest_replays = replay ? a->saved_shot : 0;
    a->parted = FALSE;
    memcpy(a->launch_bumpers, a->table.bumpers, sizeof a->launch_bumpers);
    /* So the lines and tags are traced again when this shot ends. */
    a->traced_latest = -1;
    a->traced_tags[0] = '\0';
    update_saved_controls(a);
    trace(a, "launch x=%.1f y=%.1f angle=%.1f speed=%.0f", a->sim.x, a->sim.y, shot->angle_deg,
          shot->speed);
    start_ticking(a);
    gtk_widget_queue_draw(a->canvas);
}

static void launch(App *a)
{
    play(a, FALSE);
}

static void replay_saved(App *a)
{
    if (has_saved(a))
        play(a, TRUE);
}

/* Keeps the latest shot, as it was played, on the table: its line stays put
 * while the layout changes, its ball runs along that line again beside every
 * shot launched after it, and it can be replayed. Replaces any shot saved
 * before. */
static void save_shot(App *a)
{
    if (!can_save(a))
        return;
    a->saved = a->latest;
    a->saved_inputs = a->latest_inputs;
    a->saved_shot = a->latest_shot;
    memcpy(a->saved_bumpers, a->launch_bumpers, sizeof a->saved_bumpers);
    gtk_label_set_text(GTK_LABEL(a->saved_label), gtk_label_get_text(GTK_LABEL(a->last_label)));
    trace(a, "save shot=%d points=%d marks=%d", a->saved_shot, a->saved.n_points,
          a->saved.n_hits);
    update_saved_controls(a);
    gtk_widget_queue_draw(a->canvas);
}

static void forget_saved(App *a)
{
    if (!has_saved(a))
        return;
    shotline_clear(&a->saved);
    a->saved_shot = 0;
    gtk_label_set_text(GTK_LABEL(a->saved_label), NO_SAVED_SHOT_TEXT);
    trace(a, "forget");
    update_saved_controls(a);
    gtk_widget_queue_draw(a->canvas);
}

/* Puts the ringed bumper, the one that parted the replay from the saved line,
 * back exactly where it stood for the saved shot, and replays at once: the
 * replay now keeps to the saved line there, as far as the next thing that has
 * changed. */
static void put_bumper_back(App *a)
{
    int i;
    if (!can_put_back(a, &i)) {
        if (ringed_bumper_moved(a, &i))
            trace(a, "putback blocked bumper=%d", i);
        return;
    }
    a->table.bumpers[i].x = a->saved_bumpers[i].x;
    a->table.bumpers[i].y = a->saved_bumpers[i].y;
    if (a->drag == PICK_BUMPER && a->drag_index == i)
        a->drag = PICK_NONE;
    trace(a, "putback bumper=%d x=%.2f y=%.2f", i, a->table.bumpers[i].x, a->table.bumpers[i].y);
    edited(a);
    trace_preview(a);
    replay_saved(a);
}

/* Stops a shot in play and keeps its line. With the ball already waiting,
 * wipes the shot lines instead. */
static void reset_ball(App *a)
{
    if (a->sim.in_play)
        finish_shot(a, FALSE);
    else
        clear_lines(a);
}

static void restore_table(App *a)
{
    a->table = a->loaded;
    a->drag = a->hover = PICK_NONE;
    sim_reset(&a->sim);
    clear_lines(a);
    sync_spins(a);
    refresh(a);
    trace(a, "restore");
    trace_preview(a);
}

static void set_flippers(App *a, gboolean left, gboolean pressed)
{
    gboolean changed = FALSE;
    for (int i = 0; i < a->table.n_flippers; i++) {
        if (flipper_is_left(&a->table.flippers[i]) != left || a->held[i] == pressed)
            continue;
        a->held[i] = pressed;
        if (!a->replaying)
            a->sim.pressed[i] = pressed;
        changed = TRUE;
    }
    if (!changed)
        return;
    trace(a, "flipper %s %s", left ? "left" : "right", pressed ? "up" : "down");
    start_ticking(a);
}

/* ---- drawing ---------------------------------------------------------- */

static void update_view(App *a)
{
    double w = gtk_widget_get_allocated_width(a->canvas);
    double h = gtk_widget_get_allocated_height(a->canvas);
    double sx = (w - 2 * VIEW_MARGIN) / a->table.width;
    double sy = (h - 2 * VIEW_MARGIN) / a->table.height;
    a->scale = MAX(MIN(sx, sy), 0.05);
    a->ox = (w - a->table.width * a->scale) / 2;
    a->oy = (h - a->table.height * a->scale) / 2;
}

static void trace_button(App *a, const char *name, GtkWidget *button)
{
    int x, y, rx, ry;
    if (!gtk_widget_translate_coordinates(button, a->window, 0, 0, &x, &y))
        return;
    gdk_window_get_origin(gtk_widget_get_window(a->window), &rx, &ry);
    trace(a, "button %s x=%d y=%d", name, rx + x + gtk_widget_get_allocated_width(button) / 2,
          ry + y + gtk_widget_get_allocated_height(button) / 2);
}

/* Tells a test driver where the table and the panel's buttons are on screen. */
static void trace_view(App *a)
{
    GdkWindow *win = gtk_widget_get_window(a->canvas);
    if (!a->trace || !win)
        return;
    int rx, ry;
    gdk_window_get_origin(win, &rx, &ry);
    if (!gtk_widget_get_has_window(a->canvas)) {
        GtkAllocation alloc;
        gtk_widget_get_allocation(a->canvas, &alloc);
        rx += alloc.x;
        ry += alloc.y;
    }
    double x = rx + a->ox, y = ry + a->oy;
    if (a->scale == a->traced_scale && x == a->traced_x && y == a->traced_y)
        return;
    a->traced_scale = a->scale;
    a->traced_x = x;
    a->traced_y = y;
    trace(a, "view scale=%.5f x=%.2f y=%.2f", a->scale, x, y);
    trace_button(a, "save", a->save_button);
    trace_button(a, "replay", a->replay_button);
    trace_button(a, "forget", a->forget_button);
    trace_button(a, "restore", a->restore_button);
}

static void circle(cairo_t *cr, double x, double y, double r)
{
    cairo_new_sub_path(cr);
    cairo_arc(cr, x, y, r, 0, 2 * PI);
}

static void polyline(cairo_t *cr, const Point *pts, int n)
{
    for (int i = 0; i < n; i++)
        cairo_line_to(cr, pts[i].x, pts[i].y);
}

static void draw_playfield(cairo_t *cr, const Table *t)
{
    cairo_pattern_t *felt = cairo_pattern_create_linear(0, 0, 0, t->height);
    cairo_pattern_add_color_stop_rgb(felt, 0, 0.13, 0.25, 0.42);
    cairo_pattern_add_color_stop_rgb(felt, 1, 0.07, 0.14, 0.25);
    cairo_rectangle(cr, 0, 0, t->width, t->height);
    cairo_set_source(cr, felt);
    cairo_fill(cr);
    cairo_pattern_destroy(felt);

    /* Side and top walls; the bottom edge is open and drains the ball. */
    double half = WALL_WIDTH / 2;
    cairo_move_to(cr, -half, t->height);
    cairo_line_to(cr, -half, -half);
    cairo_line_to(cr, t->width + half, -half);
    cairo_line_to(cr, t->width + half, t->height);
    cairo_set_line_width(cr, WALL_WIDTH);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
    cairo_set_source_rgb(cr, 0.80, 0.84, 0.89);
    cairo_stroke(cr);

    const double dash[] = {7, 5};
    cairo_move_to(cr, 0, t->height);
    cairo_line_to(cr, t->width, t->height);
    cairo_set_dash(cr, dash, 2, 0);
    cairo_set_line_width(cr, 1.5);
    cairo_set_source_rgba(cr, 0.95, 0.42, 0.35, 0.9);
    cairo_stroke(cr);
    cairo_set_dash(cr, NULL, 0, 0);
}

static void draw_preview(cairo_t *cr, const App *a)
{
    const Prediction *p = &a->preview;
    double strength = a->sim.in_play ? 0.4 : 1.0;

    const double dots[] = {0.01, 5};
    polyline(cr, p->line.points, p->line.n_points);
    cairo_set_dash(cr, dots, 2, 0);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_width(cr, 2.0);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.65 * strength);
    cairo_stroke(cr);
    cairo_set_dash(cr, NULL, 0, 0);

    /* Where the ball ends up. */
    if (p->line.n_points > 1) {
        Point end = p->line.points[p->line.n_points - 1];
        circle(cr, end.x, end.y, a->table.ball_r);
        cairo_set_line_width(cr, 1.0);
        if (p->drained)
            cairo_set_source_rgba(cr, 0.95, 0.42, 0.35, strength);
        else
            cairo_set_source_rgba(cr, 1, 1, 1, 0.8 * strength);
        cairo_stroke(cr);
    }
}

/* Whether the latest shot, or the one before, has a line of its own to draw.
 * While it is also the saved shot it is drawn once, as the saved shot. */
static gboolean shows_latest(const App *a)
{
    return a->latest.n_points >= 2 && a->latest_shot != a->saved_shot;
}

static gboolean shows_before(const App *a)
{
    return a->before.n_points >= 2 && a->before_shot != a->saved_shot;
}

static void set_rgba(cairo_t *cr, const double rgb[3], double alpha)
{
    cairo_set_source_rgba(cr, rgb[0], rgb[1], rgb[2], alpha);
}

/* The shot before in violet, then the saved shot in green, with the latest
 * shot in blue on top. Where the shot before ran along the saved line, the
 * saved line keeps its own colour. */
static void draw_shot_lines(cairo_t *cr, const App *a)
{
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_width(cr, LINE_WIDTH);
    if (shows_before(a)) {
        polyline(cr, a->before.points, a->before.n_points);
        set_rgba(cr, BEFORE_RGB, 0.85);
        cairo_stroke(cr);
    }
    if (has_saved(a)) {
        polyline(cr, a->saved.points, a->saved.n_points);
        cairo_set_line_width(cr, SAVED_LINE_WIDTH);
        set_rgba(cr, SAVED_RGB, 0.9);
        cairo_stroke(cr);
    }
    cairo_set_line_width(cr, LINE_WIDTH);
    if (shows_latest(a)) {
        polyline(cr, a->latest.points, a->latest.n_points);
        set_rgba(cr, LATEST_RGB, 0.9);
        cairo_stroke(cr);
    }
}

/* A dashed ring wherever a bumper stood for the saved shot and no longer does,
 * so the saved line's bounces can be told from the layout it was played on. */
static void draw_saved_bumpers(cairo_t *cr, const App *a)
{
    if (!has_saved(a))
        return;
    const double dash[] = {4, 3};
    cairo_set_dash(cr, dash, 2, 0);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
    cairo_set_line_width(cr, 1.2);
    set_rgba(cr, SAVED_RGB, 0.9);
    for (int i = 0; i < a->table.n_bumpers; i++) {
        const Bumper *was = &a->saved_bumpers[i], *now = &a->table.bumpers[i];
        if (was->x == now->x && was->y == now->y)
            continue;
        circle(cr, was->x, was->y, was->r - 0.6);
        cairo_stroke(cr);
    }
    cairo_set_dash(cr, NULL, 0, 0);
}

/* A numbered disc, radius px on screen, where the ball was at each of a line's
 * bumper hits. */
static void draw_hit_marks(cairo_t *cr, const App *a, const ShotLine *line, double radius,
                           const double fill[4], const double ink[4])
{
    double r = radius / a->scale;
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, MARK_FONT / a->scale);
    cairo_set_line_width(cr, 1.0 / a->scale);
    for (int i = 0; i < line->n_hits; i++) {
        const LineHit *hit = &line->hits[i];
        circle(cr, hit->at.x, hit->at.y, r);
        cairo_set_source_rgba(cr, fill[0], fill[1], fill[2], fill[3]);
        cairo_fill_preserve(cr);
        cairo_set_source_rgba(cr, ink[0], ink[1], ink[2], ink[3]);
        cairo_stroke(cr);

        char text[16];
        g_snprintf(text, sizeof text, "%d", hit->number);
        cairo_text_extents_t ext;
        cairo_text_extents(cr, text, &ext);
        cairo_move_to(cr, hit->at.x - ext.x_bearing - ext.width / 2,
                      hit->at.y - ext.y_bearing - ext.height / 2);
        cairo_show_text(cr, text);
    }
}

/* The marks are drawn over the aim handle so their numbers stay readable. A
 * mark that covers the handle gets a ring in the handle's colour, so the handle
 * can still be found and grabbed there. */
static void draw_covered_handle_ring(cairo_t *cr, const App *a)
{
    if (a->sim.in_play)
        return;
    double hx, hy;
    aim_handle(a, &hx, &hy);
    /* The saved shot's larger marks first: the ring must clear those too. */
    const ShotLine *lines[] = {&a->saved, &a->latest, &a->before, &a->preview.line};
    const gboolean drawn[] = {TRUE, shows_latest(a), shows_before(a), TRUE};
    for (size_t l = 0; l < G_N_ELEMENTS(lines); l++) {
        if (!drawn[l])
            continue;
        double r = (lines[l] == &a->saved ? SAVED_MARK_RADIUS : MARK_RADIUS) / a->scale;
        for (int i = lines[l]->n_hits - 1; i >= 0; i--) {
            Point at = lines[l]->hits[i].at;
            /* Covered: no more than a sliver of the handle shows past the mark. */
            if (hypot(at.x - hx, at.y - hy) > r - HANDLE_RADIUS / 3)
                continue;
            gboolean active = a->drag == PICK_AIM || (a->drag == PICK_NONE && a->hover == PICK_AIM);
            circle(cr, at.x, at.y, r + 2.5 / a->scale);
            cairo_set_line_width(cr, 1.5 / a->scale);
            if (active)
                cairo_set_source_rgb(cr, 1, 1, 1);
            else
                cairo_set_source_rgb(cr, 1.0, 0.72, 0.10);
            cairo_stroke(cr);
            return;
        }
    }
}

/* Hit order for the preview (outlined), the shot before (violet), the saved
 * shot (green) and, on top, the latest shot (blue). */
static void draw_all_hit_marks(cairo_t *cr, const App *a)
{
    double strength = a->sim.in_play ? 0.4 : 1.0;
    draw_hit_marks(cr, a, &a->preview.line, MARK_RADIUS,
                   (double[]){0.05, 0.09, 0.17, 0.85 * strength},
                   (double[]){1.0, 0.85, 0.35, strength});
    if (shows_before(a))
        draw_hit_marks(cr, a, &a->before, MARK_RADIUS,
                       (double[]){BEFORE_RGB[0], BEFORE_RGB[1], BEFORE_RGB[2], 1},
                       (double[]){BEFORE_INK[0], BEFORE_INK[1], BEFORE_INK[2], 1});
    draw_hit_marks(cr, a, &a->saved, SAVED_MARK_RADIUS,
                   (double[]){SAVED_RGB[0], SAVED_RGB[1], SAVED_RGB[2], 1},
                   (double[]){SAVED_INK[0], SAVED_INK[1], SAVED_INK[2], 1});
    if (shows_latest(a))
        draw_hit_marks(cr, a, &a->latest, MARK_RADIUS,
                       (double[]){LATEST_RGB[0], LATEST_RGB[1], LATEST_RGB[2], 1},
                       (double[]){LATEST_INK[0], LATEST_INK[1], LATEST_INK[2], 1});
    draw_covered_handle_ring(cr, a);
}

/* Dark underneath and white on top, to show on the felt and across the shot
 * lines alike. Widths are px on screen. */
static void stroke_white(cairo_t *cr, double scale)
{
    cairo_set_source_rgba(cr, 0.03, 0.05, 0.10, 0.9);
    cairo_set_line_width(cr, 4.5 / scale);
    cairo_stroke_preserve(cr);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_set_line_width(cr, 2.0 / scale);
    cairo_stroke(cr);
}

/* The bumper behind the replay leaving the saved line: the one struck at that
 * spot by only one of the two shots, or by each differently. It is ringed
 * where it stands now, with an arrow to it from where it stood for the saved
 * shot: the move that changed the shot. Drawn under the hit marks, which sit
 * right against a bumper, so their numbers stay readable. */
static void draw_parting_bumper(cairo_t *cr, const App *a)
{
    if (!shows_parting(a))
        return;
    const Parting *p = &a->parting;
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
    if (p->bumper >= 0 && p->bumper < a->table.n_bumpers) {
        const Bumper *now = &a->table.bumpers[p->bumper], *was = &a->saved_bumpers[p->bumper];
        double ring = now->r + PARTING_RING_GAP, head = PARTING_ARROW_HEAD / a->scale;
        double dx = now->x - was->x, dy = now->y - was->y, moved = hypot(dx, dy);
        if (moved > ring + 2 * head) {
            double ux = dx / moved, uy = dy / moved;
            double tx = now->x - ux * ring, ty = now->y - uy * ring;
            cairo_move_to(cr, was->x, was->y);
            cairo_line_to(cr, tx, ty);
            /* The head's two barbs, 28 degrees either side of the shaft. */
            double ax = 0.883 * ux * head, ay = 0.883 * uy * head;  /* along the shaft */
            double bx = -0.469 * uy * head, by = 0.469 * ux * head; /* across it */
            cairo_move_to(cr, tx - ax - bx, ty - ay - by);
            cairo_line_to(cr, tx, ty);
            cairo_line_to(cr, tx - ax + bx, ty - ay + by);
            stroke_white(cr, a->scale);
        }
        circle(cr, now->x, now->y, ring);
        stroke_white(cr, a->scale);
    }
}

/* The spot where the replay left the saved line: a diamond around it, wide
 * enough to frame a hit mark there. */
static void draw_parting(cairo_t *cr, const App *a)
{
    if (!shows_parting(a))
        return;
    const Parting *p = &a->parting;
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_MITER);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
    double d = PARTING_SIZE / a->scale;
    cairo_move_to(cr, p->at.x, p->at.y - d);
    cairo_line_to(cr, p->at.x + d, p->at.y);
    cairo_line_to(cr, p->at.x, p->at.y + d);
    cairo_line_to(cr, p->at.x - d, p->at.y);
    cairo_close_path(cr);
    stroke_white(cr, a->scale);
}

/* Tells a test driver which shot lines and hit marks are on the table once the
 * ball is back. */
static void trace_lines(App *a)
{
    if (!a->trace || a->sim.in_play ||
        (a->latest.n_points == a->traced_latest && a->before.n_points == a->traced_before))
        return;
    a->traced_latest = a->latest.n_points;
    a->traced_before = a->before.n_points;
    trace(a, "lines latest=%d before=%d marks=%d,%d", a->latest.n_points, a->before.n_points,
          a->latest.n_hits, a->before.n_hits);
}

static void draw_highlight(cairo_t *cr, double x, double y, double r)
{
    circle(cr, x, y, r + 2.5);
    cairo_set_line_width(cr, 1.5);
    cairo_set_source_rgba(cr, 1, 1, 1, 0.9);
    cairo_stroke(cr);
}

static void draw_bumpers(cairo_t *cr, const App *a)
{
    for (int i = 0; i < a->table.n_bumpers; i++) {
        const Bumper *b = &a->table.bumpers[i];
        double flash = 0;
        if (a->sim.in_play && a->sim.hit_step[i] >= 0) {
            double age = (a->sim.steps - a->sim.hit_step[i]) * SIM_DT;
            flash = CLAMP(1 - age / FLASH_SECONDS, 0, 1);
        }
        circle(cr, b->x, b->y, b->r);
        cairo_set_source_rgb(cr, 0.86 + 0.14 * flash, 0.22 + 0.60 * flash, 0.27);
        cairo_fill(cr);
        circle(cr, b->x, b->y, b->r - 0.6);
        cairo_set_line_width(cr, 1.2);
        cairo_set_source_rgba(cr, 0.25, 0.04, 0.07, 0.9);
        cairo_stroke(cr);
        circle(cr, b->x, b->y, b->r * 0.6);
        cairo_set_source_rgb(cr, 0.95, 0.96 + 0.04 * flash, 0.92 - 0.3 * flash);
        cairo_fill_preserve(cr);
        cairo_set_line_width(cr, 0.8);
        cairo_set_source_rgba(cr, 0.25, 0.04, 0.07, 0.6);
        cairo_stroke(cr);

        gboolean active = a->drag == PICK_BUMPER ? a->drag_index == i
                                                 : a->hover == PICK_BUMPER && a->hover_index == i;
        if (active)
            draw_highlight(cr, b->x, b->y, b->r);
    }
}

static void draw_flippers(cairo_t *cr, const App *a)
{
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    for (int i = 0; i < a->table.n_flippers; i++) {
        const Flipper *f = &a->table.flippers[i];
        double dx, dy;
        flipper_direction(f, a->sim.lift[i], &dx, &dy);
        cairo_move_to(cr, f->px, f->py);
        cairo_line_to(cr, f->px + dx * f->length, f->py + dy * f->length);
        cairo_set_line_width(cr, 2 * FLIPPER_RADIUS);
        cairo_set_source_rgb(cr, 1.0, 0.72, 0.10);
        cairo_stroke(cr);
        circle(cr, f->px, f->py, FLIPPER_RADIUS * 0.45);
        cairo_set_source_rgb(cr, 0.35, 0.22, 0.0);
        cairo_fill(cr);
    }
}

static void draw_ball(cairo_t *cr, const App *a)
{
    double x = a->sim.x, y = a->sim.y, r = a->table.ball_r;
    cairo_pattern_t *steel =
        cairo_pattern_create_radial(x - r * 0.35, y - r * 0.4, r * 0.1, x, y, r);
    cairo_pattern_add_color_stop_rgb(steel, 0, 1, 1, 1);
    cairo_pattern_add_color_stop_rgb(steel, 1, 0.55, 0.60, 0.66);
    circle(cr, x, y, r);
    cairo_set_source(cr, steel);
    cairo_fill(cr);
    cairo_pattern_destroy(steel);
    if (a->drag == PICK_BALL || (a->drag == PICK_NONE && a->hover == PICK_BALL))
        draw_highlight(cr, x, y, r);
}

/* Where the saved shot's ball was this long after its own launch, while a new
 * shot is in play. Once the saved shot is over this is where it ended. */
static gboolean saved_ball(const App *a, Point *at, gboolean *still_running)
{
    if (!a->sim.in_play || !has_saved(a))
        return FALSE;
    *still_running = a->sim.steps < a->saved.steps[a->saved.n_points - 1];
    return shotline_at(&a->saved, a->sim.steps, at);
}

/* The saved shot playing again beside the shot in play: a ball in the saved
 * shot's colour retraces the saved line in step with the real one. */
static void draw_saved_ball(cairo_t *cr, const App *a)
{
    Point at;
    gboolean running;
    if (!saved_ball(a, &at, &running) || !running)
        return;
    circle(cr, at.x, at.y, a->table.ball_r);
    set_rgba(cr, SAVED_RGB, 0.45);
    cairo_fill_preserve(cr);
    cairo_set_line_width(cr, 1.4);
    set_rgba(cr, SAVED_RGB, 1);
    cairo_stroke(cr);
}

/* Start marker while the ball is away, aim arrow while it is waiting. */
static void draw_start(cairo_t *cr, const App *a)
{
    const Table *t = &a->table;
    if (a->sim.in_play) {
        const double dash[] = {2.5, 2.5};
        circle(cr, t->ball_x, t->ball_y, t->ball_r);
        cairo_set_dash(cr, dash, 2, 0);
        cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
        cairo_set_line_width(cr, 1.0);
        cairo_set_source_rgba(cr, 1, 1, 1, 0.5);
        cairo_stroke(cr);
        cairo_set_dash(cr, NULL, 0, 0);
        return;
    }
    double hx, hy;
    aim_handle(a, &hx, &hy);
    cairo_move_to(cr, t->ball_x, t->ball_y);
    cairo_line_to(cr, hx, hy);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_width(cr, 1.8);
    cairo_set_source_rgb(cr, 1.0, 0.72, 0.10);
    cairo_stroke(cr);
    circle(cr, hx, hy, HANDLE_RADIUS);
    cairo_set_source_rgb(cr, 1.0, 0.72, 0.10);
    cairo_fill_preserve(cr);
    cairo_set_line_width(cr, 1.0);
    cairo_set_source_rgb(cr, 0.35, 0.22, 0.0);
    cairo_stroke(cr);
    if (a->drag == PICK_AIM || (a->drag == PICK_NONE && a->hover == PICK_AIM))
        draw_highlight(cr, hx, hy, HANDLE_RADIUS);
}

/* Angle and speed next to the handle while it is hovered or dragged. */
static void draw_aim_readout(cairo_t *cr, const App *a, double canvas_width)
{
    if (a->sim.in_play || !(a->drag == PICK_AIM || (a->drag == PICK_NONE && a->hover == PICK_AIM)))
        return;
    char text[64];
    g_snprintf(text, sizeof text, "%.1f\302\260  %.0f mm/s", a->table.shot.angle_deg,
               a->table.shot.speed);
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
    cairo_set_font_size(cr, 12);
    cairo_text_extents_t ext;
    cairo_text_extents(cr, text, &ext);

    double hx, hy;
    aim_handle(a, &hx, &hy);
    double gap = (HANDLE_RADIUS + 4) * a->scale + 6;
    double w = ext.x_advance + 12, h = 22;
    double x = a->ox + hx * a->scale + gap;
    double y = a->oy + hy * a->scale - h / 2;
    if (x + w > canvas_width - 4)
        x = a->ox + hx * a->scale - gap - w;
    y = MAX(y, 4);

    cairo_rectangle(cr, x, y, w, h);
    cairo_set_source_rgba(cr, 0.05, 0.06, 0.08, 0.85);
    cairo_fill(cr);
    cairo_move_to(cr, x + 6, y + 15);
    cairo_set_source_rgb(cr, 1, 1, 1);
    cairo_show_text(cr, text);
}

typedef struct {
    double x, y, w, h;
} Box;

typedef struct {
    const char *name;
    const double *rgb, *ink;
    double x, y;  /* canvas px: the ball or line end the tag names */
    int side;     /* +1 to sit right of that point, -1 left */
} Tag;

static gboolean boxes_touch(const Box *p, const Box *q)
{
    const double apart = 2;
    return p->x < q->x + q->w + apart && q->x < p->x + p->w + apart &&
           p->y < q->y + q->h + apart && q->y < p->y + p->h + apart;
}

/* A place for a w-wide tag beside its point: on the side asked for, else the
 * other side, level with the point; when both are off the canvas or under a
 * tag already placed, the same one row up, one row down, and so on. */
static Box place_tag(const Tag *tag, double w, double reach, const Box *placed, int n_placed,
                     double canvas_w, double canvas_h)
{
    const double edge = 2, pitch = TAG_HEIGHT + 3;
    Box fallback = {0, 0, w, TAG_HEIGHT};
    for (int row = 0; row < 7; row++) {
        double shift = (row % 2 ? -1 : 1) * ((row + 1) / 2) * pitch;
        for (int flip = 0; flip < 2; flip++) {
            int side = flip ? -tag->side : tag->side;
            Box box = {side > 0 ? tag->x + reach : tag->x - reach - w,
                       tag->y - TAG_HEIGHT / 2 + shift, w, TAG_HEIGHT};
            box.y = CLAMP(box.y, edge, MAX(edge, canvas_h - edge - TAG_HEIGHT));
            if (row == 0 && flip == 0)
                fallback = box;
            if (box.x < edge || box.x + w > canvas_w - edge)
                continue;
            gboolean clear = TRUE;
            for (int i = 0; i < n_placed && clear; i++)
                clear = !boxes_touch(&box, &placed[i]);
            if (clear)
                return box;
        }
    }
    fallback.x = CLAMP(fallback.x, edge, MAX(edge, canvas_w - edge - w));
    return fallback;
}

static void line_end(const App *a, const ShotLine *line, double *x, double *y)
{
    Point end = line->points[line->n_points - 1];
    *x = a->ox + end.x * a->scale;
    *y = a->oy + end.y * a->scale;
}

/* While a shot is saved, every shot line carries a tag in its own colour
 * saying which shot it is; the latest shot's says Replay when it is the saved
 * shot played again. A tag sits at the end of its line; during play the latest
 * shot's tag rides with the ball and the saved shot's with its ball. */
static void draw_tags(cairo_t *cr, App *a, double canvas_w, double canvas_h)
{
    Tag tags[MAX_TAGS];
    int n = 0;
    if (has_saved(a)) {
        Tag saved = {"Saved", SAVED_RGB, SAVED_INK, 0, 0, -1};
        Point at;
        gboolean running;
        if (saved_ball(a, &at, &running)) {
            saved.x = a->ox + at.x * a->scale;
            saved.y = a->oy + at.y * a->scale;
        } else {
            line_end(a, &a->saved, &saved.x, &saved.y);
        }
        if (a->sim.in_play || shows_latest(a)) {
            Tag latest = {latest_is_replay(a) ? "Replay" : "Latest", LATEST_RGB, LATEST_INK, 0, 0,
                          +1};
            if (a->sim.in_play) {
                latest.x = a->ox + a->sim.x * a->scale;
                latest.y = a->oy + a->sim.y * a->scale;
            } else {
                line_end(a, &a->latest, &latest.x, &latest.y);
            }
            /* Each of the two on its outer side, clear of the other's point. */
            if (saved.x > latest.x + 4) {
                saved.side = +1;
                latest.side = -1;
            }
            tags[n++] = latest;
        }
        tags[n++] = saved;
        if (shows_before(a)) {
            Tag before = {"Before", BEFORE_RGB, BEFORE_INK, 0, 0, +1};
            line_end(a, &a->before, &before.x, &before.y);
            tags[n++] = before;
        }
    }

    Box boxes[MAX_TAGS];
    char traced[sizeof a->traced_tags] = "";
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, TAG_FONT);
    cairo_font_extents_t font;
    cairo_font_extents(cr, &font);
    double reach = a->table.ball_r * a->scale + TAG_GAP;
    for (int i = 0; i < n; i++) {
        const Tag *tag = &tags[i];
        cairo_text_extents_t ext;
        cairo_text_extents(cr, tag->name, &ext);
        boxes[i] = place_tag(tag, ext.x_advance + 2 * TAG_PAD, reach, boxes, i, canvas_w, canvas_h);
        const Box *box = &boxes[i];

        double r = 4;
        cairo_new_sub_path(cr);
        cairo_arc(cr, box->x + box->w - r, box->y + r, r, -PI / 2, 0);
        cairo_arc(cr, box->x + box->w - r, box->y + box->h - r, r, 0, PI / 2);
        cairo_arc(cr, box->x + r, box->y + box->h - r, r, PI / 2, PI);
        cairo_arc(cr, box->x + r, box->y + r, r, PI, 3 * PI / 2);
        cairo_close_path(cr);
        set_rgba(cr, tag->rgb, 1);
        cairo_fill_preserve(cr);
        cairo_set_line_width(cr, 1.0);
        set_rgba(cr, tag->ink, 1);
        cairo_stroke(cr);
        cairo_move_to(cr, box->x + TAG_PAD,
                      box->y + (box->h - font.ascent - font.descent) / 2 + font.ascent);
        cairo_show_text(cr, tag->name);

        size_t used = strlen(traced);
        g_snprintf(traced + used, sizeof traced - used, " %s=%.0f,%.0f,%.0f,%.0f", tag->name,
                   a->traced_x - a->ox + box->x, a->traced_y - a->oy + box->y, box->w, box->h);
    }

    /* Tells a test driver where the tags are on screen once the ball is back. */
    if (a->trace && !a->sim.in_play && strcmp(traced, a->traced_tags) != 0) {
        g_strlcpy(a->traced_tags, traced, sizeof a->traced_tags);
        trace(a, "tags%s", n ? traced : " none");
    }
}

static gboolean on_draw(GtkWidget *widget, cairo_t *cr, gpointer data)
{
    App *a = data;
    trace_view(a);
    trace_lines(a);

    cairo_set_source_rgb(cr, 0.09, 0.10, 0.12);
    cairo_paint(cr);

    cairo_save(cr);
    cairo_translate(cr, a->ox, a->oy);
    cairo_scale(cr, a->scale, a->scale);
    draw_playfield(cr, &a->table);
    draw_preview(cr, a);
    draw_shot_lines(cr, a);
    draw_saved_bumpers(cr, a);
    draw_bumpers(cr, a);
    draw_flippers(cr, a);
    draw_start(cr, a);
    draw_parting_bumper(cr, a);
    draw_all_hit_marks(cr, a);
    draw_parting(cr, a);
    draw_saved_ball(cr, a);
    draw_ball(cr, a);
    cairo_restore(cr);

    double width = gtk_widget_get_allocated_width(widget);
    draw_tags(cr, a, width, gtk_widget_get_allocated_height(widget));
    draw_aim_readout(cr, a, width);
    return FALSE;
}

static void on_size_allocate(GtkWidget *widget, GdkRectangle *allocation, gpointer data)
{
    (void)widget;
    (void)allocation;
    update_view(data);
}

/* ---- pointer ---------------------------------------------------------- */

static double distance(double ax, double ay, double bx, double by)
{
    return hypot(ax - bx, ay - by);
}

/* What a press at table position (x, y) would grab. The ball and its aim can
 * only be changed while the ball is waiting on its start position. */
static Pick pick(const App *a, double x, double y, int *index)
{
    const Table *t = &a->table;
    double slop = PICK_SLOP / a->scale;
    if (!a->sim.in_play) {
        double hx, hy;
        aim_handle(a, &hx, &hy);
        /* Distances to each one's edge. A slow shot's handle sits right beside
         * the ball: a press on the ball must still move the ball, never the
         * aim, and in the gap between them the nearer one wins. */
        double to_ball = distance(x, y, t->ball_x, t->ball_y) - t->ball_r;
        double to_handle = distance(x, y, hx, hy) - HANDLE_RADIUS;
        if (to_ball <= 0 || (to_ball <= slop && to_ball < to_handle))
            return PICK_BALL;
        if (to_handle <= slop)
            return PICK_AIM;
    }
    for (int i = t->n_bumpers - 1; i >= 0; i--) {
        if (distance(x, y, t->bumpers[i].x, t->bumpers[i].y) <= t->bumpers[i].r) {
            *index = i;
            return PICK_BUMPER;
        }
    }
    return PICK_NONE;
}

static void update_hover(App *a, double x, double y)
{
    int index = 0;
    Pick hover = pick(a, x, y, &index);
    if (hover == a->hover && index == a->hover_index)
        return;
    a->hover = hover;
    a->hover_index = index;
    set_cursor(a, hover == PICK_NONE ? NULL : "grab");
    gtk_widget_queue_draw(a->canvas);
}

static void drag_to(App *a, double x, double y)
{
    x += a->grab_dx;
    y += a->grab_dy;
    switch (a->drag) {
    case PICK_BALL:
        if (table_place_ball(&a->table, x, y))
            edited(a);
        break;
    case PICK_BUMPER:
        if (table_place_bumper(&a->table, a->drag_index, x, y))
            edited(a);
        break;
    case PICK_AIM: {
        double dx = x - a->table.ball_x, dy = y - a->table.ball_y;
        double reach = hypot(dx, dy);
        if (reach < 1e-6)
            break;
        double speed = (reach - a->table.ball_r - AIM_GAP) / AIM_SCALE;
        set_shot(a, atan2(dx, -dy) * 180.0 / PI, round(speed / DRAG_SPEED_STEP) * DRAG_SPEED_STEP);
        break;
    }
    case PICK_NONE:
        break;
    }
}

static void to_table(const App *a, double px, double py, double *x, double *y)
{
    *x = (px - a->ox) / a->scale;
    *y = (py - a->oy) / a->scale;
}

static gboolean on_press(GtkWidget *widget, GdkEventButton *e, gpointer data)
{
    App *a = data;
    gtk_widget_grab_focus(widget);
    if (e->type != GDK_BUTTON_PRESS || e->button != GDK_BUTTON_PRIMARY || a->drag != PICK_NONE)
        return TRUE;
    double x, y, ox = 0, oy = 0;
    to_table(a, e->x, e->y, &x, &y);
    Pick target = pick(a, x, y, &a->drag_index);
    switch (target) {
    case PICK_AIM:
        aim_handle(a, &ox, &oy);
        break;
    case PICK_BALL:
        ox = a->table.ball_x;
        oy = a->table.ball_y;
        break;
    case PICK_BUMPER:
        ox = a->table.bumpers[a->drag_index].x;
        oy = a->table.bumpers[a->drag_index].y;
        break;
    case PICK_NONE:
        return TRUE;
    }
    a->drag = target;
    a->grab_dx = ox - x;
    a->grab_dy = oy - y;
    set_cursor(a, "grabbing");
    gtk_widget_queue_draw(a->canvas);
    return TRUE;
}

static gboolean on_motion(GtkWidget *widget, GdkEventMotion *e, gpointer data)
{
    App *a = data;
    (void)widget;
    double x, y;
    to_table(a, e->x, e->y, &x, &y);
    if (a->drag != PICK_NONE)
        drag_to(a, x, y);
    else
        update_hover(a, x, y);
    return TRUE;
}

static gboolean on_release(GtkWidget *widget, GdkEventButton *e, gpointer data)
{
    App *a = data;
    (void)widget;
    if (e->button != GDK_BUTTON_PRIMARY)
        return TRUE;
    const Table *t = &a->table;
    switch (a->drag) {
    case PICK_BALL:
        trace(a, "ball x=%.2f y=%.2f", t->ball_x, t->ball_y);
        break;
    case PICK_BUMPER:
        trace(a, "bumper index=%d x=%.2f y=%.2f", a->drag_index, t->bumpers[a->drag_index].x,
              t->bumpers[a->drag_index].y);
        break;
    case PICK_AIM:
        trace(a, "aim angle=%.1f speed=%.0f", t->shot.angle_deg, t->shot.speed);
        break;
    case PICK_NONE:
        break;
    }
    if (a->drag != PICK_NONE)
        trace_preview(a);
    a->drag = PICK_NONE;
    /* Force the cursor and highlight to match whatever is under the pointer now. */
    a->hover = PICK_NONE;
    a->hover_index = -1;
    set_cursor(a, NULL);
    double x, y;
    to_table(a, e->x, e->y, &x, &y);
    update_hover(a, x, y);
    gtk_widget_queue_draw(a->canvas);
    return TRUE;
}

static gboolean on_leave(GtkWidget *widget, GdkEventCrossing *e, gpointer data)
{
    App *a = data;
    (void)widget;
    (void)e;
    if (a->drag == PICK_NONE && a->hover != PICK_NONE) {
        a->hover = PICK_NONE;
        gtk_widget_queue_draw(a->canvas);
    }
    return FALSE;
}

/* ---- keyboard and widgets --------------------------------------------- */

static gboolean on_key(GtkWidget *widget, GdkEventKey *e, gpointer data)
{
    App *a = data;
    (void)widget;
    gboolean down = e->type == GDK_KEY_PRESS;
    if (e->state & (GDK_CONTROL_MASK | GDK_MOD1_MASK | GDK_SUPER_MASK))
        return FALSE;
    switch (e->keyval) {
    case GDK_KEY_Left:
    case GDK_KEY_z:
    case GDK_KEY_Z:
        set_flippers(a, TRUE, down);
        return TRUE;
    case GDK_KEY_Right:
    case GDK_KEY_slash:
    case GDK_KEY_question:
        set_flippers(a, FALSE, down);
        return TRUE;
    case GDK_KEY_space:
        /* X reports a held key as release/press pairs sharing one timestamp;
         * holding Space must not relaunch on every repeat. */
        if (!down)
            a->launch_release_time = e->time;
        else if (e->time != a->launch_release_time || e->time == 0)
            launch(a);
        return TRUE;
    case GDK_KEY_r:
    case GDK_KEY_R:
        if (down)
            reset_ball(a);
        return TRUE;
    case GDK_KEY_s:
    case GDK_KEY_S:
        if (down)
            save_shot(a);
        return TRUE;
    case GDK_KEY_p:
    case GDK_KEY_P:
        if (down)
            replay_saved(a);
        return TRUE;
    case GDK_KEY_b:
    case GDK_KEY_B:
        if (down)
            put_bumper_back(a);
        return TRUE;
    default:
        return FALSE;
    }
}

static gboolean on_focus_out(GtkWidget *widget, GdkEventFocus *e, gpointer data)
{
    (void)widget;
    (void)e;
    set_flippers(data, TRUE, FALSE);
    set_flippers(data, FALSE, FALSE);
    return FALSE;
}

static void on_spin_changed(GtkSpinButton *spin, gpointer data)
{
    App *a = data;
    (void)spin;
    if (a->syncing)
        return;
    set_shot(a, gtk_spin_button_get_value(GTK_SPIN_BUTTON(a->angle_spin)),
             gtk_spin_button_get_value(GTK_SPIN_BUTTON(a->speed_spin)));
    trace(a, "aim angle=%.1f speed=%.0f", a->table.shot.angle_deg, a->table.shot.speed);
    trace_preview(a);
}

static void on_launch_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    launch(data);
}

static void on_reset_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    reset_ball(data);
}

static void on_save_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    save_shot(data);
}

static void on_replay_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    replay_saved(data);
}

static void on_putback_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    put_bumper_back(data);
}

/* Tells a test driver where this button is; it comes and goes with the mark. */
static void on_putback_allocated(GtkWidget *button, GdkRectangle *allocation, gpointer data)
{
    App *a = data;
    (void)allocation;
    if (a->trace && gtk_widget_get_window(a->window))
        trace_button(a, "putback", button);
}

static void on_forget_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    forget_saved(data);
}

static void on_restore_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    restore_table(data);
}

static GtkWidget *heading(const char *text)
{
    GtkWidget *label = gtk_label_new(NULL);
    set_heading(label, text);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_widget_set_margin_top(label, 8);
    return label;
}

static GtkWidget *paragraph(const char *text)
{
    GtkWidget *label = gtk_label_new(text);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_label_set_line_wrap(GTK_LABEL(label), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 30);
    return label;
}

static GtkWidget *button(const char *text, GCallback callback, App *a)
{
    GtkWidget *b = gtk_button_new_with_label(text);
    g_signal_connect(b, "clicked", callback, a);
    return b;
}

static GtkWidget *spin_row(GtkGrid *grid, int row, const char *name, const char *unit, double lo,
                           double hi, double step, int digits, App *a)
{
    GtkWidget *label = gtk_label_new(name);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    GtkWidget *spin = gtk_spin_button_new_with_range(lo, hi, step);
    gtk_spin_button_set_digits(GTK_SPIN_BUTTON(spin), (guint)digits);
    gtk_entry_set_width_chars(GTK_ENTRY(spin), 7);
    g_signal_connect(spin, "value-changed", G_CALLBACK(on_spin_changed), a);
    gtk_grid_attach(grid, label, 0, row, 1, 1);
    gtk_grid_attach(grid, spin, 1, row, 1, 1);
    GtkWidget *unit_label = gtk_label_new(unit);
    gtk_label_set_xalign(GTK_LABEL(unit_label), 0);
    gtk_grid_attach(grid, unit_label, 2, row, 1, 1);
    return spin;
}

static GtkWidget *build_panel(App *a)
{
    GtkWidget *panel = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    g_object_set(panel, "margin", 14, NULL);
    GtkBox *box = GTK_BOX(panel);

    gtk_box_pack_start(box, heading("Shot"), FALSE, FALSE, 0);
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    a->angle_spin = spin_row(GTK_GRID(grid), 0, "Angle", "\302\260", -179.9, 180.0, 0.5, 1, a);
    a->speed_spin = spin_row(GTK_GRID(grid), 1, "Speed", "mm/s", 0, SHOT_MAX_SPEED, 10, 0, a);
    gtk_box_pack_start(box, grid, FALSE, FALSE, 0);
    gtk_box_pack_start(box, paragraph("0\302\260 is straight up the table; negative aims left."),
                       FALSE, FALSE, 0);

    GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_box_set_homogeneous(GTK_BOX(buttons), TRUE);
    gtk_box_pack_start(GTK_BOX(buttons), button("Launch", G_CALLBACK(on_launch_clicked), a), TRUE,
                       TRUE, 0);
    gtk_box_pack_start(GTK_BOX(buttons), button("Reset ball", G_CALLBACK(on_reset_clicked), a),
                       TRUE, TRUE, 0);
    gtk_box_pack_start(box, buttons, FALSE, FALSE, 4);

    GtkWidget *saving = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    a->save_button = button("Save shot", G_CALLBACK(on_save_clicked), a);
    gtk_widget_set_tooltip_text(a->save_button,
                                "Keep the latest shot to play again beside new ones (S)");
    a->replay_button = button("Replay saved", G_CALLBACK(on_replay_clicked), a);
    gtk_widget_set_tooltip_text(a->replay_button,
                                "Play the saved shot again, live, on the table as it is now (P)");
    a->forget_button = button("Forget saved", G_CALLBACK(on_forget_clicked), a);
    gtk_box_pack_start(GTK_BOX(saving), a->save_button, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(saving), a->replay_button, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(saving), a->forget_button, TRUE, TRUE, 0);
    gtk_box_pack_start(box, saving, FALSE, FALSE, 0);

    gtk_box_pack_start(box, heading("Preview (flippers at rest)"), FALSE, FALSE, 0);
    a->preview_label = paragraph("");
    gtk_box_pack_start(box, a->preview_label, FALSE, FALSE, 0);

    a->latest_heading = heading("");
    gtk_box_pack_start(box, a->latest_heading, FALSE, FALSE, 0);
    a->last_label = paragraph(NO_SHOT_TEXT);
    gtk_box_pack_start(box, a->last_label, FALSE, FALSE, 0);
    a->parting_label = paragraph("");
    gtk_widget_set_no_show_all(a->parting_label, TRUE);
    gtk_box_pack_start(box, a->parting_label, FALSE, FALSE, 0);
    a->putback_button = button("Put ringed bumper back", G_CALLBACK(on_putback_clicked), a);
    gtk_widget_set_tooltip_text(a->putback_button,
                                "Move the ringed bumper back to where it stood for the saved "
                                "shot, and replay (B)");
    gtk_widget_set_no_show_all(a->putback_button, TRUE);
    g_signal_connect(a->putback_button, "size-allocate", G_CALLBACK(on_putback_allocated), a);
    gtk_box_pack_start(box, a->putback_button, FALSE, FALSE, 0);

    a->before_heading = heading("");
    gtk_box_pack_start(box, a->before_heading, FALSE, FALSE, 0);
    a->before_label = paragraph(NO_EARLIER_SHOT_TEXT);
    gtk_box_pack_start(box, a->before_label, FALSE, FALSE, 0);

    gtk_box_pack_start(box, heading("Saved shot (green line)"), FALSE, FALSE, 0);
    a->saved_label = paragraph(NO_SAVED_SHOT_TEXT);
    gtk_box_pack_start(box, a->saved_label, FALSE, FALSE, 0);
    gtk_box_pack_start(box, paragraph("Numbers on a line mark its bumper hits in order."), FALSE,
                       FALSE, 4);

    gtk_box_pack_start(box, heading("Controls"), FALSE, FALSE, 0);
    gtk_box_pack_start(
        box,
        paragraph("Drag the ball to place it.\n"
                  "Drag the orange handle to aim and set the speed.\n"
                  "Drag a bumper to move it, even mid-shot.\n"
                  "Space launches, or replays the shot.\n"
                  "R puts the ball back; R again clears the shot lines.\n"
                  "S saves the latest shot to replay beside new ones.\n"
                  "P replays the saved shot live on the current table.\n"
                  "B puts the ringed bumper back and replays.\n"
                  "Left / Right arrows (or Z and /) work the flippers."),
        FALSE, FALSE, 0);

    a->restore_button = button("Restore table", G_CALLBACK(on_restore_clicked), a);
    gtk_box_pack_end(box, a->restore_button, FALSE, FALSE, 0);
    update_saved_controls(a);
    return panel;
}

static void build_window(App *a)
{
    a->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(a->window), "Pinball Table Lab");
    gtk_window_set_default_size(GTK_WINDOW(a->window), 880, 840);
    g_signal_connect(a->window, "destroy", G_CALLBACK(gtk_main_quit), NULL);
    g_signal_connect(a->window, "key-press-event", G_CALLBACK(on_key), a);
    g_signal_connect(a->window, "key-release-event", G_CALLBACK(on_key), a);
    g_signal_connect(a->window, "focus-out-event", G_CALLBACK(on_focus_out), a);

    a->canvas = gtk_drawing_area_new();
    gtk_widget_set_size_request(a->canvas, 260, 400);
    gtk_widget_set_can_focus(a->canvas, TRUE);
    gtk_widget_add_events(a->canvas, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK |
                                         GDK_POINTER_MOTION_MASK | GDK_LEAVE_NOTIFY_MASK);
    g_signal_connect(a->canvas, "draw", G_CALLBACK(on_draw), a);
    g_signal_connect(a->canvas, "size-allocate", G_CALLBACK(on_size_allocate), a);
    g_signal_connect(a->canvas, "button-press-event", G_CALLBACK(on_press), a);
    g_signal_connect(a->canvas, "button-release-event", G_CALLBACK(on_release), a);
    g_signal_connect(a->canvas, "motion-notify-event", G_CALLBACK(on_motion), a);
    g_signal_connect(a->canvas, "leave-notify-event", G_CALLBACK(on_leave), a);

    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_box_pack_start(GTK_BOX(row), a->canvas, TRUE, TRUE, 0);
    /* The panel fits the default window; in a shorter one it scrolls, so the
     * window never has to grow with the panel's text. */
    GtkWidget *scroller = gtk_scrolled_window_new(NULL, NULL);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroller), GTK_POLICY_NEVER,
                                   GTK_POLICY_AUTOMATIC);
    gtk_container_add(GTK_CONTAINER(scroller), build_panel(a));
    gtk_box_pack_start(GTK_BOX(row), scroller, FALSE, FALSE, 0);
    gtk_container_add(GTK_CONTAINER(a->window), row);
}

int main(int argc, char **argv)
{
    gboolean want_trace = FALSE;
    GOptionEntry options[] = {
        {"trace", 0, 0, G_OPTION_ARG_NONE, &want_trace,
         "Print table events to standard output", NULL},
        {NULL, 0, 0, G_OPTION_ARG_NONE, NULL, NULL, NULL},
    };
    GError *error = NULL;
    if (!gtk_init_with_args(&argc, &argv, "[TABLE.json]", options, NULL, &error)) {
        fprintf(stderr, "pinball-lab: %s\n", error ? error->message : "cannot open a display");
        return 1;
    }
    if (argc > 2) {
        fprintf(stderr, "usage: pinball-lab [--trace] [TABLE.json]\n");
        return 2;
    }
    const char *path = argc == 2 ? argv[1] : DEFAULT_TABLE;

    App *a = g_new0(App, 1);
    a->trace = want_trace;
    a->hover_index = -1;
    char err[512];
    if (!table_load(path, &a->loaded, err, sizeof err)) {
        fprintf(stderr, "pinball-lab: %s\n", err);
        return 1;
    }
    a->table = a->loaded;
    sim_init(&a->sim, &a->table);

    build_window(a);
    update_view(a);
    sync_spins(a);
    refresh(a);
    gtk_widget_show_all(a->window);
    gtk_widget_grab_focus(a->canvas);
    gtk_main();
    return 0;
}
