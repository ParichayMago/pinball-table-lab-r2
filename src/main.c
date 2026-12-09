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
#define KICK_STEP 1.0
#define KICK_NUDGE 10.0     /* mm/s per press of the Kick box's buttons or of Up and Down in it */

/* Under the Kick box: how fast the selected bumper threw the ball off in the
 * saved shot and in the latest one, a row each. */
#define SPEED_ROWS 2

#define DRIFT_HEIGHT 16.0   /* px: the drift a bumper wears on the table */
#define DRIFT_PAD 5.0
#define DRIFT_FONT 11.0

#define MINUS "\342\210\222"
#define PLUS_MINUS "\302\261"
/* The widest thing the panel may have to say beside the Kick box. */
#define WIDEST_DRIFT "saved 2500 <b>" MINUS "2500</b>"

/* A replay set off by a change of kick is played out on the spot, for this
 * much table time; one still in play after that carries on live. */
#define AT_ONCE_SECONDS PREDICT_SECONDS
#define SPEED_MAX_HITS 3    /* of one shot's hits on that bumper; the rest are counted */

/* A press on a bumper selects it, and moves it only once the pointer has gone
 * this far, so that a click with an unsteady hand leaves the layout alone. */
#define CLICK_SLACK 4.0     /* px */

/* The selected bumper's mark: four corner arcs around it, outside the rings
 * that the pointer and a replay put round a bumper. */
#define SELECT_GAP 8.5      /* mm outside the bumper */
#define SELECT_ARC (50.0 * PI / 180.0)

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

/* The one button that undoes what a replay's ringed bumper did to the shot. */
#define PUT_BACK_TEXT "Put ringed bumper back"
#define PUT_BACK_TIP \
    "Move the ringed bumper back to where it stood for the saved shot, and replay (B)"
#define PUT_KICK_BACK_TEXT "Put ringed bumper's kick back"
#define PUT_KICK_BACK_TIP \
    "Give the ringed bumper the kick it had for the saved shot, and replay (B)"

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
    gboolean latest_at_once;  /* the latest shot is a replay set off by a change of kick */
    gboolean committing;    /* a shot about to be played is taking in the Kick box's number */
    ShotInputs replay_inputs;  /* what that shot is being played from */
    int latest_replays;     /* the saved shot the latest shot played again; 0 if it did not */
    gboolean held[MAX_FLIPPERS];  /* the flipper keys; they work the flippers except in a replay */
    gboolean parted;        /* the latest shot, a replay, has left the saved line... */
    Parting parting;        /* ...here; first is the saved shot, second the replay */

    Pick drag, hover;
    int drag_index, hover_index;
    double grab_dx, grab_dy; /* dragged object's position minus the pointer's */
    double press_x, press_y; /* canvas px where the drag's press landed */
    gboolean drag_moving;    /* the pointer has left that spot: the object follows it */
    int selected;            /* the bumper whose kick is in the panel, or -1 */

    double scale, ox, oy;    /* table mm -> canvas px */

    GtkWidget *window, *canvas, *angle_spin, *speed_spin, *preview_label, *last_label,
        *before_label, *saved_label, *parting_label, *latest_heading, *before_heading,
        *save_button, *replay_button, *forget_button, *putback_button, *restore_button,
        *bumper_heading, *kick_spin, *kick_note, *speeds, *speed_cells[SPEED_ROWS][3];
    GtkWidget *kick_drift;   /* beside the Kick box: the saved shot's kick and the drift from it */
    GtkWidget *reset_kicks_button;
    /* What the Bumper section last said, and which bumpers had drifted, to tell a change. */
    char *shown_note, *shown_drift, *shown_drifted;
    GtkSizeGroup *row_labels; /* keeps the panel's number boxes in one column */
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
static void update_bumper_note(App *a);

/* The layout or the shot changed. A resting ball follows its start position.
 * Lines of earlier shots stay, to compare against the new preview. */
static void edited(App *a)
{
    if (!a->sim.in_play)
        sim_reset(&a->sim);
    update_parting_controls(a);
    update_bumper_note(a);
    refresh(a);
}

static gboolean has_selection(const App *a)
{
    return a->selected >= 0 && a->selected < a->table.n_bumpers;
}

/* Puts the selected bumper's kick in the panel's Kick box. With no bumper
 * selected the box is empty and greyed out. Rewrites whatever is being typed
 * there, so call only when the selection or the model's kick has changed. */
static void sync_kick(App *a)
{
    gboolean selected = has_selection(a);
    gtk_widget_set_sensitive(a->kick_spin, selected);
    a->syncing = TRUE;
    if (selected)
        gtk_spin_button_set_value(GTK_SPIN_BUTTON(a->kick_spin),
                                  a->table.bumpers[a->selected].kick);
    else
        gtk_entry_set_text(GTK_ENTRY(a->kick_spin), "");
    a->syncing = FALSE;
    update_bumper_note(a);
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

static gboolean latest_is_replay(const App *a);

/* A speed as the panel gives it: to the nearest tenth of a mm/s, without the
 * tenth when it is zero, so that a ball thrown off at a bumper's kick reads as
 * that kick and one that bounced off a little faster does not. */
static void speed_text(char *buf, size_t len, double speed)
{
    g_snprintf(buf, len, fabs(speed - rint(speed)) < 0.05 ? "%.0f" : "%.1f", speed);
}

/* How fast a bumper threw the ball off each time a shot struck it, with the
 * numbers those hits carry on the shot's line. */
static void describe_bumper_hits(GString *out, const ShotLine *line, int bumper, gboolean in_play)
{
    int listed = 0, more = 0;
    for (int i = 0; i < line->n_hits; i++) {
        const LineHit *hit = &line->hits[i];
        if (hit->bumper != bumper)
            continue;
        if (listed == SPEED_MAX_HITS) {
            more++;
            continue;
        }
        char speed[32];
        speed_text(speed, sizeof speed, hit->off);
        g_string_append_printf(out, "%s%s\302\240(hit\302\240%d)", listed ? ", " : "off at ", speed,
                               hit->number);
        listed++;
    }
    if (more)
        g_string_append_printf(out, " and %d more", more);
    if (!listed)
        g_string_append(out, in_play ? "has not struck it yet" : "did not strike it");
}

/* How far a bumper's kick is from the kick it had for the saved shot; 0 with
 * no shot saved. */
static double kick_drift(const App *a, int index)
{
    return has_saved(a) ? a->table.bumpers[index].kick - a->saved_bumpers[index].kick : 0;
}

/* A drift as the panel and the table give it: signed, in mm/s. */
static void drift_text(char *buf, size_t len, double drift)
{
    char by[32];
    speed_text(by, sizeof by, fabs(drift));
    g_snprintf(buf, len, "%s%s", drift > 0 ? "+" : drift < 0 ? MINUS : PLUS_MINUS, by);
}

/* The button that gives every bumper the saved shot's kick again: there to be
 * pressed while any bumper's kick has drifted from it. */
static void update_kick_reset(App *a)
{
    GString *drifted = g_string_new(NULL);
    int n = 0;
    for (int i = 0; i < a->table.n_bumpers; i++) {
        if (kick_drift(a, i) == 0)
            continue;
        g_string_append_printf(drifted, " %d:%+g", i, kick_drift(a, i));
        n++;
    }
    if (!a->shown_drifted || strcmp(drifted->str, a->shown_drifted) != 0) {
        g_free(a->shown_drifted);
        a->shown_drifted = g_strdup(drifted->str);
        gtk_widget_set_sensitive(a->reset_kicks_button, n > 0);
        char tip[200];
        g_snprintf(tip, sizeof tip,
                   "Give every bumper the kick it had for the saved shot, and replay it. %s",
                   n == 0   ? "No bumper's kick has drifted from it."
                   : n == 1 ? "One bumper's kick has drifted from it: the one marked on the table."
                            : "The bumpers marked on the table have drifted from it.");
        gtk_widget_set_tooltip_text(a->reset_kicks_button, tip);
        /* Tells a test driver which bumpers the table now marks, and by how much. */
        trace(a, "drifted%s", n ? drifted->str : " none");
    }
    g_string_free(drifted, TRUE);
}

/* Beside the Kick box while a shot is saved: the kick the selected bumper had
 * for that shot, and how far the kick in the box has drifted from it. */
static void update_kick_drift(App *a)
{
    char markup[120] = "";
    if (has_selection(a) && has_saved(a)) {
        char saved[32], drift[40];
        speed_text(saved, sizeof saved, a->saved_bumpers[a->selected].kick);
        drift_text(drift, sizeof drift, kick_drift(a, a->selected));
        g_snprintf(markup, sizeof markup, "saved %s <b>%s</b>", saved, drift);
    }
    if (a->shown_drift && strcmp(markup, a->shown_drift) == 0)
        return;
    g_free(a->shown_drift);
    a->shown_drift = g_strdup(markup);
    gtk_label_set_markup(GTK_LABEL(a->kick_drift), markup);
    /* Tells a test driver what the panel now says there. */
    const char *text = gtk_label_get_text(GTK_LABEL(a->kick_drift));
    trace(a, "drift %s", *text ? text : "none");
}

typedef struct {
    const char *name;
    const ShotLine *line;
    double kick;        /* the bumper's, when that shot left */
    gboolean in_play;
} SpeedRow;

/* The Bumper section's heading and button, what is beside its Kick box, and
 * what is under it. For the
 * selected bumper that is a row for the saved shot and a row for the latest
 * one, named as their tags on the table are: the kick the bumper had for that
 * shot, and the speed the ball came off it at. A kick changes a path only
 * where it changes that speed. Call when the selection or the saved shot
 * changes, and when the latest shot starts, ends or strikes a bumper. */
static void update_bumper_note(App *a)
{
    update_kick_drift(a);
    update_kick_reset(a);
    SpeedRow rows[SPEED_ROWS];
    int n = 0;
    const char *heading = "Bumper", *note = "Click a bumper on the table to select it.";
    if (has_selection(a)) {
        int i = a->selected;
        heading = "Bumper (orange corners)";
        note = "Throws the ball off at this speed or faster.";
        if (has_saved(a))
            rows[n++] = (SpeedRow){"Saved", &a->saved, a->saved_bumpers[i].kick, FALSE};
        if (a->latest_shot && a->latest_shot != a->saved_shot)
            rows[n++] = (SpeedRow){latest_is_replay(a) ? "Replay" : "Latest", &a->latest,
                                   a->launch_bumpers[i].kick, a->sim.in_play};
    }

    char kick[SPEED_ROWS][40];
    GString *hits[SPEED_ROWS], *all = g_string_new(n ? heading : note);
    for (int r = 0; r < n; r++) {
        char number[32];
        speed_text(number, sizeof number, rows[r].kick);
        g_snprintf(kick[r], sizeof kick[r], "kick %s", number);
        hits[r] = g_string_new(NULL);
        describe_bumper_hits(hits[r], rows[r].line, a->selected, rows[r].in_play);
        g_string_append_printf(all, "|%s, %s: %s", rows[r].name, kick[r], hits[r]->str);
    }
    /* Leave the panel alone, and whatever is being read in it, unless it has
     * something new to say. */
    if (!a->shown_note || strcmp(all->str, a->shown_note) != 0) {
        set_heading(a->bumper_heading, heading);
        gtk_label_set_text(GTK_LABEL(a->kick_note), note);
        gtk_widget_set_visible(a->kick_note, n == 0);
        gtk_widget_set_visible(a->speeds, n > 0);
        for (int r = 0; r < SPEED_ROWS; r++) {
            const char *cells[] = {r < n ? rows[r].name : "", r < n ? kick[r] : "",
                                   r < n ? hits[r]->str : ""};
            for (int c = 0; c < 3; c++) {
                gtk_label_set_text(GTK_LABEL(a->speed_cells[r][c]), cells[c]);
                gtk_widget_set_visible(a->speed_cells[r][c], r < n);
            }
        }
        /* Tells a test driver what the panel now says. */
        trace(a, "note %s", n ? strchr(all->str, '|') + 1 : all->str);
        g_free(a->shown_note);
        a->shown_note = g_strdup(all->str);
    }
    for (int r = 0; r < n; r++)
        g_string_free(hits[r], TRUE);
    g_string_free(all, TRUE);
}

/* Gives a bumper another kick, kept at the precision the Kick box displays,
 * and returns whether that changed it. A number that the kick it has already
 * displays as changes nothing, so a fixture's finer kick outlasts being shown;
 * rint rounds as the box does. */
static gboolean set_kick(App *a, int index, double kick)
{
    if (index < 0 || index >= a->table.n_bumpers)
        return FALSE;
    double shown = rint(a->table.bumpers[index].kick / KICK_STEP) * KICK_STEP;
    kick = rint(CLAMP(kick, 0.0, BUMPER_MAX_KICK) / KICK_STEP) * KICK_STEP;
    if (kick == shown || !table_set_bumper_kick(&a->table, index, kick))
        return FALSE;
    if (index == a->selected && gtk_spin_button_get_value(GTK_SPIN_BUTTON(a->kick_spin)) != kick)
        sync_kick(a);
    trace(a, "kick bumper=%d kick=%g", index, a->table.bumpers[index].kick);
    edited(a);
    trace_preview(a);
    return TRUE;
}

/* Selects a bumper, or none with -1. The selected bumper's kick goes in the
 * Kick box, which takes the keyboard with the number marked: typing replaces
 * it, and Up and Down nudge it. */
static void select_bumper(App *a, int index)
{
    gboolean changed = index != a->selected;
    a->selected = index;
    sync_kick(a);
    if (has_selection(a)) {
        gtk_widget_grab_focus(a->kick_spin);
        trace(a, "select bumper=%d kick=%g field=%s", index, a->table.bumpers[index].kick,
              gtk_entry_get_text(GTK_ENTRY(a->kick_spin)));
    } else if (changed) {
        trace(a, "select none");
    }
    gtk_widget_queue_draw(a->canvas);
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

typedef enum { UNDO_NOTHING, UNDO_MOVE, UNDO_KICK } Undo;

/* What has changed, since the saved shot, about the bumper ringed for parting
 * the replay from the saved line, and so what putting it back would undo: its
 * kick if it threw the two shots off the same spot differently, else its
 * place. */
static Undo ringed_bumper_change(const App *a, int *index)
{
    int i = a->parting.bumper;
    if (!shows_parting(a) || i < 0 || i >= a->table.n_bumpers)
        return UNDO_NOTHING;
    *index = i;
    const Bumper *now = &a->table.bumpers[i], *was = &a->saved_bumpers[i];
    if (a->parting.struck == STRUCK_ALIKE && now->kick != was->kick)
        return UNDO_KICK;
    return now->x != was->x || now->y != was->y ? UNDO_MOVE : UNDO_NOTHING;
}

/* Whether that change can be undone. A kick always can. A bumper can go back
 * to exactly where it stood for the saved shot unless something placed since,
 * another bumper or the ball, is in the way. */
static gboolean can_put_back(const App *a, int *index)
{
    Undo undo = ringed_bumper_change(a, index);
    if (undo != UNDO_MOVE)
        return undo == UNDO_KICK;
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
    int index = -1;
    Undo undo = ringed_bumper_change(a, &index);
    gboolean able = can_put_back(a, &index);
    const char *name = undo == UNDO_KICK ? PUT_KICK_BACK_TEXT : PUT_BACK_TEXT;
    if (strcmp(gtk_button_get_label(GTK_BUTTON(a->putback_button)), name) != 0) {
        gtk_button_set_label(GTK_BUTTON(a->putback_button), name);
        gtk_widget_set_tooltip_text(a->putback_button,
                                    undo == UNDO_KICK ? PUT_KICK_BACK_TIP : PUT_BACK_TIP);
    }
    gtk_widget_set_visible(a->putback_button, undo != UNDO_NOTHING);
    gtk_widget_set_sensitive(a->putback_button, able);
    if (!latest_is_replay(a)) {
        gtk_widget_hide(a->parting_label);
        return;
    }
    static const char *const why[] = {
        [STRUCK_NEITHER] = ".",
        [STRUCK_FIRST] = ", where the saved shot struck the ringed bumper.",
        [STRUCK_SECOND] = ", where it struck the ringed bumper and the saved shot did not.",
        [STRUCK_BOTH] = ", where it struck the ringed bumper at another spot than the saved shot.",
        [STRUCK_ALIKE] = ", where the ringed bumper threw it off at another speed than the saved "
                         "shot.",
    };
    char text[320], kicked[160];
    const char *reason = why[a->parting.struck];
    if (undo == UNDO_KICK) {
        double now = a->table.bumpers[index].kick, was = a->saved_bumpers[index].kick;
        g_snprintf(kicked, sizeof kicked,
                   ", where the ringed bumper threw it off %s than the saved shot: its kick "
                   "is %g\302\240mm/s and was %g.",
                   now > was ? "faster" : "slower", now, was);
        reason = kicked;
    }
    if (a->parted)
        g_snprintf(text, sizeof text,
                   "Left the green line after %.2f\302\240s, at the diamond mark%s%s",
                   a->parting.step * SIM_DT, reason,
                   undo == UNDO_MOVE && !able ? " It cannot be put back: its old place is taken."
                                              : "");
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
    static const char *const struck[] = {"neither", "saved", "replay", "both", "alike"};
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
    update_bumper_note(a);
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
    if (a->latest.hits_seen != marked)
        update_bumper_note(a);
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
static void play(App *a, gboolean replay, gboolean at_once)
{
    /* A kick typed in the box but not yet entered counts for this shot, which
     * is then the answer to it: it sets off no replay of its own. */
    if (has_selection(a)) {
        a->committing = TRUE;
        gtk_spin_button_update(GTK_SPIN_BUTTON(a->kick_spin));
        a->committing = FALSE;
    }
    if (a->drag == PICK_BALL || a->drag == PICK_AIM)
        a->drag = PICK_NONE;
    a->hover = PICK_NONE;
    set_cursor(a, NULL);
    if (a->sim.in_play)
        finish_shot(a, FALSE);
    /* Replays played at once, one after another as a kick is nudged, are one
     * shot being adjusted: each takes the place of the one before it. */
    gboolean in_place = at_once && a->latest_at_once && latest_is_replay(a);
    a->latest_at_once = at_once;
    if (a->latest.n_points >= 2 && !in_place) {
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
        trace(a, at_once ? "replay saved=%d at-once" : "replay saved=%d", a->saved_shot);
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
    if (at_once) {
        long limit = (long)(AT_ONCE_SECONDS / SIM_DT + 0.5);
        while (a->sim.in_play && a->sim.steps < limit)
            step(a);
    }
    gtk_widget_queue_draw(a->canvas);
}

static void launch(App *a)
{
    play(a, FALSE, FALSE);
}

static void replay_saved(App *a)
{
    if (has_saved(a))
        play(a, TRUE, FALSE);
}

/* The answer to a change of kick while a shot is saved: the saved shot is
 * replayed and played out on the spot, so that its whole line, and what the
 * panel says of it, follow the kick as it is nudged. A shot launched from the
 * ball's start and still in play is left to run; the kick has changed for it
 * too. */
static void replay_at_once(App *a)
{
    if (has_saved(a) && (!a->sim.in_play || a->replaying))
        play(a, TRUE, TRUE);
}

/* Gives every bumper whose kick has drifted the kick it had for the saved
 * shot, all in one go, and replays at once as any change of kick does. */
static void reset_kicks(App *a)
{
    int n = 0;
    for (int i = 0; i < a->table.n_bumpers; i++) {
        if (kick_drift(a, i) == 0)
            continue;
        a->table.bumpers[i].kick = a->saved_bumpers[i].kick;
        n++;
    }
    if (n == 0)
        return;
    sync_kick(a);
    trace(a, "kicks-reset n=%d", n);
    edited(a);
    trace_preview(a);
    replay_at_once(a);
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
 * back as it was for the saved shot, and replays at once: exactly where it
 * stood then, or with the kick it had then if its kick is what parted them.
 * The replay now keeps to the saved line there, as far as the next thing that
 * has changed. */
static void put_bumper_back(App *a)
{
    int i = -1;
    Undo undo = ringed_bumper_change(a, &i);
    if (!can_put_back(a, &i)) {
        if (undo != UNDO_NOTHING)
            trace(a, "putback blocked bumper=%d", i);
        return;
    }
    if (undo == UNDO_KICK) {
        a->table.bumpers[i].kick = a->saved_bumpers[i].kick;
        if (i == a->selected)
            sync_kick(a);
        trace(a, "putback bumper=%d kick=%g", i, a->table.bumpers[i].kick);
    } else {
        a->table.bumpers[i].x = a->saved_bumpers[i].x;
        a->table.bumpers[i].y = a->saved_bumpers[i].y;
        if (a->drag == PICK_BUMPER && a->drag_index == i)
            a->drag = PICK_NONE;
        trace(a, "putback bumper=%d x=%.2f y=%.2f", i, a->table.bumpers[i].x,
              a->table.bumpers[i].y);
    }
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
    sync_kick(a);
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

    /* The Kick box: its corner on screen and its size. */
    int kx, ky;
    if (gtk_widget_translate_coordinates(a->kick_spin, a->window, 0, 0, &kx, &ky)) {
        gdk_window_get_origin(gtk_widget_get_window(a->window), &rx, &ry);
        trace(a, "field kick x=%d y=%d w=%d h=%d", rx + kx, ry + ky,
              gtk_widget_get_allocated_width(a->kick_spin),
              gtk_widget_get_allocated_height(a->kick_spin));
    }
    trace_button(a, "resetkicks", a->reset_kicks_button);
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

/* Four corner arcs around the selected bumper, in the aim handle's colour.
 * Drawn under the hit marks, whose numbers stay readable. */
static void draw_selection(cairo_t *cr, const App *a)
{
    if (!has_selection(a))
        return;
    const Bumper *b = &a->table.bumpers[a->selected];
    for (int corner = 0; corner < 4; corner++) {
        double middle = PI / 4 + corner * PI / 2;
        cairo_new_sub_path(cr);
        cairo_arc(cr, b->x, b->y, b->r + SELECT_GAP, middle - SELECT_ARC / 2,
                  middle + SELECT_ARC / 2);
    }
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_source_rgba(cr, 0.03, 0.05, 0.10, 0.9);
    cairo_set_line_width(cr, 5.5 / a->scale);
    cairo_stroke_preserve(cr);
    cairo_set_source_rgb(cr, 1.0, 0.72, 0.10);
    cairo_set_line_width(cr, 3.0 / a->scale);
    cairo_stroke(cr);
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
/* On every bumper whose kick is not what it was for the saved shot, how far it
 * has drifted: after more than one has been changed, the table shows which.
 * In canvas px, like the aim readout, to stay readable at any zoom. */
static void draw_kick_drifts(cairo_t *cr, const App *a)
{
    cairo_select_font_face(cr, "Sans", CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_BOLD);
    cairo_set_font_size(cr, DRIFT_FONT);
    cairo_font_extents_t font;
    cairo_font_extents(cr, &font);
    for (int i = 0; i < a->table.n_bumpers; i++) {
        if (kick_drift(a, i) == 0)
            continue;
        char text[40];
        drift_text(text, sizeof text, kick_drift(a, i));
        cairo_text_extents_t ext;
        cairo_text_extents(cr, text, &ext);
        double w = ext.x_advance + 2 * DRIFT_PAD, h = DRIFT_HEIGHT, r = h / 2;
        double x = a->ox + a->table.bumpers[i].x * a->scale - w / 2;
        double y = a->oy + a->table.bumpers[i].y * a->scale - h / 2;
        cairo_new_sub_path(cr);
        cairo_arc(cr, x + w - r, y + r, r, -PI / 2, PI / 2);
        cairo_arc(cr, x + r, y + r, r, PI / 2, 3 * PI / 2);
        cairo_close_path(cr);
        cairo_set_source_rgba(cr, 0.05, 0.06, 0.08, 0.92);
        cairo_fill(cr);
        cairo_move_to(cr, x + DRIFT_PAD, y + (h - font.ascent - font.descent) / 2 + font.ascent);
        cairo_set_source_rgb(cr, 1, 1, 1);
        cairo_show_text(cr, text);
    }
}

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
    draw_selection(cr, a);
    draw_all_hit_marks(cr, a);
    draw_parting(cr, a);
    draw_saved_ball(cr, a);
    draw_ball(cr, a);
    cairo_restore(cr);

    double width = gtk_widget_get_allocated_width(widget);
    draw_kick_drifts(cr, a);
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
        select_bumper(a, a->drag_index);
        break;
    case PICK_NONE:
        /* A press on the bare table lets go of the selected bumper. */
        select_bumper(a, -1);
        return TRUE;
    }
    a->drag = target;
    a->drag_moving = target != PICK_BUMPER;
    a->press_x = e->x;
    a->press_y = e->y;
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
    if (a->drag == PICK_NONE) {
        update_hover(a, x, y);
        return TRUE;
    }
    if (!a->drag_moving && distance(e->x, e->y, a->press_x, a->press_y) >= CLICK_SLACK)
        a->drag_moving = TRUE;
    if (a->drag_moving)
        drag_to(a, x, y);
    return TRUE;
}

static gboolean on_release(GtkWidget *widget, GdkEventButton *e, gpointer data)
{
    App *a = data;
    (void)widget;
    if (e->button != GDK_BUTTON_PRIMARY)
        return TRUE;
    const Table *t = &a->table;
    /* A click that only selected a bumper moved nothing. */
    if (!a->drag_moving)
        a->drag = PICK_NONE;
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

static void on_kick_changed(GtkSpinButton *spin, gpointer data)
{
    App *a = data;
    if (a->syncing || !has_selection(a))
        return;
    if (set_kick(a, a->selected, gtk_spin_button_get_value(spin)) && !a->committing)
        replay_at_once(a);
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

static void on_reset_kicks_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    reset_kicks(data);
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
                           double hi, double step, int digits, GCallback changed, App *a)
{
    GtkWidget *label = gtk_label_new(name);
    gtk_label_set_xalign(GTK_LABEL(label), 0);
    gtk_size_group_add_widget(a->row_labels, label);
    GtkWidget *spin = gtk_spin_button_new_with_range(lo, hi, step);
    gtk_spin_button_set_digits(GTK_SPIN_BUTTON(spin), (guint)digits);
    gtk_entry_set_width_chars(GTK_ENTRY(spin), 7);
    g_signal_connect(spin, "value-changed", changed, a);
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
    a->row_labels = gtk_size_group_new(GTK_SIZE_GROUP_HORIZONTAL);

    gtk_box_pack_start(box, heading("Shot"), FALSE, FALSE, 0);
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 8);
    a->angle_spin = spin_row(GTK_GRID(grid), 0, "Angle", "\302\260", -179.9, 180.0, 0.5, 1,
                             G_CALLBACK(on_spin_changed), a);
    a->speed_spin = spin_row(GTK_GRID(grid), 1, "Speed", "mm/s", 0, SHOT_MAX_SPEED, 10, 0,
                             G_CALLBACK(on_spin_changed), a);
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

    GtkWidget *bumper_top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    a->bumper_heading = heading("");
    gtk_box_pack_start(GTK_BOX(bumper_top), a->bumper_heading, TRUE, TRUE, 0);
    a->reset_kicks_button = button("Reset kicks", G_CALLBACK(on_reset_kicks_clicked), a);
    /* The keyboard stays in the Kick box, to go on nudging from the saved kick. */
    gtk_widget_set_focus_on_click(a->reset_kicks_button, FALSE);
    gtk_box_pack_end(GTK_BOX(bumper_top), a->reset_kicks_button, FALSE, FALSE, 0);
    gtk_box_pack_start(box, bumper_top, FALSE, FALSE, 0);
    GtkWidget *bumper = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(bumper), 8);
    a->kick_spin = spin_row(GTK_GRID(bumper), 0, "Kick", "mm/s", 0, BUMPER_MAX_KICK, KICK_NUDGE,
                            0, G_CALLBACK(on_kick_changed), a);
    gtk_spin_button_set_numeric(GTK_SPIN_BUTTON(a->kick_spin), TRUE);
    /* No climb rate: a held arrow or button keeps to one nudge at a time, so
     * the replay's line can be followed as it moves. */
    gtk_spin_button_configure(GTK_SPIN_BUTTON(a->kick_spin), NULL, 0, 0);
    gtk_widget_set_tooltip_text(a->kick_spin,
                                "The least speed the selected bumper throws the ball off at. "
                                "A ball that bounces off faster by itself is not slowed. "
                                "While a shot is saved, each change replays it at once.");
    a->kick_drift = gtk_label_new(NULL);
    gtk_label_set_xalign(GTK_LABEL(a->kick_drift), 0);
    gtk_widget_set_tooltip_text(a->kick_drift,
                                "The kick this bumper had for the saved shot, and how far the "
                                "kick in the box is from it, in mm/s.");
    /* Room for the most it can say is kept always, so that the panel does not
     * change width as the numbers do. */
    PangoLayout *widest = gtk_widget_create_pango_layout(a->kick_drift, NULL);
    pango_layout_set_markup(widest, WIDEST_DRIFT, -1);
    int drift_width;
    pango_layout_get_pixel_size(widest, &drift_width, NULL);
    g_object_unref(widest);
    gtk_widget_set_size_request(a->kick_drift, drift_width, -1);
    gtk_grid_attach(GTK_GRID(bumper), a->kick_drift, 3, 0, 1, 1);
    gtk_box_pack_start(box, bumper, FALSE, FALSE, 0);
    a->kick_note = paragraph("");
    gtk_widget_set_no_show_all(a->kick_note, TRUE);
    gtk_box_pack_start(box, a->kick_note, FALSE, FALSE, 0);
    a->speeds = gtk_grid_new();
    gtk_grid_set_column_spacing(GTK_GRID(a->speeds), 10);
    gtk_grid_set_row_spacing(GTK_GRID(a->speeds), 2);
    gtk_widget_set_no_show_all(a->speeds, TRUE);
    for (int r = 0; r < SPEED_ROWS; r++) {
        for (int c = 0; c < 3; c++) {
            /* The last column takes the room that is left and wraps in it. */
            GtkWidget *cell = c == 2 ? paragraph("") : gtk_label_new("");
            gtk_label_set_xalign(GTK_LABEL(cell), 0);
            gtk_widget_set_valign(cell, GTK_ALIGN_START);
            gtk_widget_set_hexpand(cell, c == 2);
            gtk_grid_attach(GTK_GRID(a->speeds), cell, c, r, 1, 1);
            a->speed_cells[r][c] = cell;
        }
    }
    /* Said outright, so that the column's wish for room stops here and does
     * not widen the panel. */
    gtk_widget_set_hexpand(a->speeds, FALSE);
    gtk_widget_set_tooltip_text(a->speeds,
                                "The kick the selected bumper had for each shot, and how fast "
                                "it threw the ball off at each of that shot's hits on it, in "
                                "mm/s.");
    gtk_box_pack_start(box, a->speeds, FALSE, FALSE, 0);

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
    a->putback_button = button(PUT_BACK_TEXT, G_CALLBACK(on_putback_clicked), a);
    gtk_widget_set_tooltip_text(a->putback_button, PUT_BACK_TIP);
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
                  "Click a bumper to select it and set its kick.\n"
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
    gtk_window_set_default_size(GTK_WINDOW(a->window), 902, 970);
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
    a->selected = -1;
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
    sync_kick(a);
    refresh(a);
    gtk_widget_show_all(a->window);
    gtk_widget_grab_focus(a->canvas);
    gtk_main();
    return 0;
}
