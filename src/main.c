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

#define NO_SHOT_TEXT "No shot yet."
#define NO_EARLIER_SHOT_TEXT "No earlier shot."

typedef enum { PICK_NONE, PICK_AIM, PICK_BALL, PICK_BUMPER } Pick;

typedef struct {
    Table table;
    Table loaded;           /* as read from the fixture, for "Restore table" */
    Sim sim;
    Prediction preview;
    ShotLine latest;        /* the shot in play, or the last one played */
    ShotLine before;        /* the shot before it, kept to compare */

    Pick drag, hover;
    int drag_index, hover_index;
    double grab_dx, grab_dy; /* dragged object's position minus the pointer's */

    double scale, ox, oy;    /* table mm -> canvas px */

    GtkWidget *window, *canvas, *angle_spin, *speed_spin, *preview_label, *last_label,
        *before_label;
    gboolean syncing;        /* spin buttons are being set from the model */
    guint tick_id;
    gint64 last_frame;
    double backlog;          /* seconds of simulation still owed */
    guint32 launch_release_time;

    gboolean trace;
    double traced_scale, traced_x, traced_y;
    int traced_latest, traced_before;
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

/* The layout or the shot changed. A resting ball follows its start position.
 * Lines of earlier shots stay, to compare against the new preview. */
static void edited(App *a)
{
    if (!a->sim.in_play)
        sim_reset(&a->sim);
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
    gtk_widget_queue_draw(a->canvas);
}

static void clear_lines(App *a)
{
    shotline_clear(&a->latest);
    shotline_clear(&a->before);
    gtk_label_set_text(GTK_LABEL(a->last_label), NO_SHOT_TEXT);
    gtk_label_set_text(GTK_LABEL(a->before_label), NO_EARLIER_SHOT_TEXT);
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

static void launch(App *a)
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
        gtk_label_set_text(GTK_LABEL(a->before_label),
                           gtk_label_get_text(GTK_LABEL(a->last_label)));
    }
    gtk_label_set_text(GTK_LABEL(a->last_label), "In play\342\200\246");
    sim_launch(&a->sim);
    shotline_start(&a->latest, &a->sim);
    trace(a, "launch x=%.1f y=%.1f angle=%.1f speed=%.0f", a->sim.x, a->sim.y,
          a->table.shot.angle_deg, a->table.shot.speed);
    start_ticking(a);
    gtk_widget_queue_draw(a->canvas);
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
        if (flipper_is_left(&a->table.flippers[i]) != left || a->sim.pressed[i] == pressed)
            continue;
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

/* Tells a test driver where the table is on screen. */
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

/* The shot before in violet, with the latest shot in blue on top. */
static void draw_shot_lines(cairo_t *cr, const App *a)
{
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    cairo_set_line_width(cr, 1.6);
    if (a->before.n_points >= 2) {
        polyline(cr, a->before.points, a->before.n_points);
        cairo_set_source_rgba(cr, 0.80, 0.56, 0.98, 0.85);
        cairo_stroke(cr);
    }
    if (a->latest.n_points >= 2) {
        polyline(cr, a->latest.points, a->latest.n_points);
        cairo_set_source_rgba(cr, 0.30, 0.79, 0.94, 0.9);
        cairo_stroke(cr);
    }
}

/* A numbered disc where the ball was at each of a line's bumper hits. */
static void draw_hit_marks(cairo_t *cr, const App *a, const ShotLine *line, const double fill[4],
                           const double ink[4])
{
    double r = MARK_RADIUS / a->scale;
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
    double r = MARK_RADIUS / a->scale;
    const ShotLine *lines[] = {&a->latest, &a->before, &a->preview.line};
    for (size_t l = 0; l < G_N_ELEMENTS(lines); l++) {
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

/* Hit order for the preview (outlined), the shot before (violet) and, on top,
 * the latest shot (blue). */
static void draw_all_hit_marks(cairo_t *cr, const App *a)
{
    double strength = a->sim.in_play ? 0.4 : 1.0;
    draw_hit_marks(cr, a, &a->preview.line, (double[]){0.05, 0.09, 0.17, 0.85 * strength},
                   (double[]){1.0, 0.85, 0.35, strength});
    draw_hit_marks(cr, a, &a->before, (double[]){0.80, 0.56, 0.98, 1},
                   (double[]){0.12, 0.04, 0.20, 1});
    draw_hit_marks(cr, a, &a->latest, (double[]){0.30, 0.79, 0.94, 1},
                   (double[]){0.02, 0.10, 0.17, 1});
    draw_covered_handle_ring(cr, a);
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
    draw_bumpers(cr, a);
    draw_flippers(cr, a);
    draw_start(cr, a);
    draw_all_hit_marks(cr, a);
    draw_ball(cr, a);
    cairo_restore(cr);

    draw_aim_readout(cr, a, gtk_widget_get_allocated_width(widget));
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

static void on_restore_clicked(GtkButton *button, gpointer data)
{
    (void)button;
    restore_table(data);
}

static GtkWidget *heading(const char *text)
{
    GtkWidget *label = gtk_label_new(NULL);
    char *markup = g_markup_printf_escaped("<b>%s</b>", text);
    gtk_label_set_markup(GTK_LABEL(label), markup);
    g_free(markup);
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

    gtk_box_pack_start(box, heading("Preview (flippers at rest)"), FALSE, FALSE, 0);
    a->preview_label = paragraph("");
    gtk_box_pack_start(box, a->preview_label, FALSE, FALSE, 0);

    gtk_box_pack_start(box, heading("Latest shot (blue line)"), FALSE, FALSE, 0);
    a->last_label = paragraph(NO_SHOT_TEXT);
    gtk_box_pack_start(box, a->last_label, FALSE, FALSE, 0);

    gtk_box_pack_start(box, heading("Shot before (violet line)"), FALSE, FALSE, 0);
    a->before_label = paragraph(NO_EARLIER_SHOT_TEXT);
    gtk_box_pack_start(box, a->before_label, FALSE, FALSE, 0);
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
                  "Left / Right arrows (or Z and /) work the flippers."),
        FALSE, FALSE, 0);

    gtk_box_pack_end(box, button("Restore table", G_CALLBACK(on_restore_clicked), a), FALSE, FALSE,
                     0);
    return panel;
}

static void build_window(App *a)
{
    a->window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(a->window), "Pinball Table Lab");
    gtk_window_set_default_size(GTK_WINDOW(a->window), 760, 740);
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
    gtk_box_pack_start(GTK_BOX(row), build_panel(a), FALSE, FALSE, 0);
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
