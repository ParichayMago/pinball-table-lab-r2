#include "table.h"

#include <errno.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"

#define PI 3.14159265358979323846

/* Starting shot for a freshly loaded table: up and to the left, into the
 * bumper cluster of the stock fixture. */
#define DEFAULT_SHOT_ANGLE -17.5
#define DEFAULT_SHOT_SPEED 1100.0

/* Clearance kept between placed objects so nothing starts in contact. */
#define PLACE_GAP 0.5
#define SWEEP_SAMPLES 5

typedef struct {
    const char *path;
    char *err;
    size_t errlen;
    bool failed;
} Loader;

static void load_error(Loader *ld, const char *fmt, ...)
{
    if (ld->failed)
        return;
    ld->failed = true;
    char msg[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    snprintf(ld->err, ld->errlen, "%s: %s", ld->path, msg);
}

static char *read_file(Loader *ld)
{
    FILE *f = fopen(ld->path, "rb");
    if (!f) {
        load_error(ld, "%s", strerror(errno));
        return NULL;
    }
    size_t cap = 4096, len = 0;
    char *buf = malloc(cap);
    if (!buf)
        abort();
    for (;;) {
        len += fread(buf + len, 1, cap - len - 1, f);
        if (len < cap - 1)
            break;
        cap *= 2;
        buf = realloc(buf, cap);
        if (!buf)
            abort();
    }
    bool bad = ferror(f) != 0;
    fclose(f);
    if (bad) {
        load_error(ld, "could not read the file");
        free(buf);
        return NULL;
    }
    buf[len] = '\0';
    if (strlen(buf) != len) {
        load_error(ld, "not a text file");
        free(buf);
        return NULL;
    }
    return buf;
}

static double number_member(Loader *ld, const Json *obj, const char *where, const char *key)
{
    const Json *v = json_get(obj, key);
    if (!v || v->type != JSON_NUMBER) {
        load_error(ld, "%s\"%s\" must be a number", where, key);
        return 0;
    }
    return v->number;
}

/* Reads an array of exactly n numbers, e.g. a point or [x, y, radius]. */
static bool number_list(const Json *v, double *out, size_t n)
{
    if (!v || v->type != JSON_ARRAY || v->count != n)
        return false;
    for (size_t i = 0; i < n; i++) {
        if (v->items[i]->type != JSON_NUMBER)
            return false;
        out[i] = v->items[i]->number;
    }
    return true;
}

static void check_label(Loader *ld, const Json *root, const char *key, const char *expected)
{
    const Json *v = json_get(root, key);
    if (!v)
        return;
    if (v->type != JSON_STRING || strcmp(v->string, expected) != 0)
        load_error(ld, "\"%s\" must be \"%s\"; other values are not supported", key, expected);
}

static void read_table(Loader *ld, const Json *root, Table *t)
{
    if (root->type != JSON_OBJECT) {
        load_error(ld, "the table must be a JSON object");
        return;
    }
    check_label(ld, root, "units", "mm");
    check_label(ld, root, "origin", "top left");

    t->width = number_member(ld, root, "", "width");
    t->height = number_member(ld, root, "", "height");
    if (!ld->failed && !(t->width > 0 && t->height > 0))
        load_error(ld, "\"width\" and \"height\" must be positive");

    const Json *ball = json_get(root, "ball");
    if (!ball || ball->type != JSON_OBJECT) {
        load_error(ld, "\"ball\" must be an object with x, y and radius");
        return;
    }
    t->ball_x = number_member(ld, ball, "ball ", "x");
    t->ball_y = number_member(ld, ball, "ball ", "y");
    t->ball_r = number_member(ld, ball, "ball ", "radius");
    if (ld->failed)
        return;
    if (!(t->ball_r > 0)) {
        load_error(ld, "ball \"radius\" must be positive");
        return;
    }
    if (t->ball_x < t->ball_r || t->ball_x > t->width - t->ball_r || t->ball_y < t->ball_r ||
        t->ball_y > t->height - t->ball_r) {
        load_error(ld, "the ball must start inside the table");
        return;
    }

    const Json *bumpers = json_get(root, "bumpers");
    if (bumpers) {
        if (bumpers->type != JSON_ARRAY) {
            load_error(ld, "\"bumpers\" must be a list");
            return;
        }
        if (bumpers->count > MAX_BUMPERS) {
            load_error(ld, "at most %d bumpers are supported", MAX_BUMPERS);
            return;
        }
        for (size_t i = 0; i < bumpers->count; i++) {
            const Json *b = bumpers->items[i];
            double v[4] = {0, 0, 0, BUMPER_DEFAULT_KICK};
            size_t n = b->type == JSON_ARRAY && b->count == 4 ? 4 : 3;
            if (!number_list(b, v, n) || !(v[2] > 0)) {
                load_error(ld,
                           "bumpers[%zu] must be [x, y, radius] or [x, y, radius, kick] "
                           "with a positive radius",
                           i);
                return;
            }
            if (!(v[3] >= 0 && v[3] <= BUMPER_MAX_KICK)) {
                load_error(ld, "bumpers[%zu] must have a kick from 0 to %.0f", i,
                           BUMPER_MAX_KICK);
                return;
            }
            t->bumpers[i] = (Bumper){v[0], v[1], v[2], v[3]};
        }
        t->n_bumpers = (int)bumpers->count;
    }

    const Json *flippers = json_get(root, "flippers");
    if (flippers) {
        if (flippers->type != JSON_ARRAY) {
            load_error(ld, "\"flippers\" must be a list");
            return;
        }
        if (flippers->count > MAX_FLIPPERS) {
            load_error(ld, "at most %d flippers are supported", MAX_FLIPPERS);
            return;
        }
        for (size_t i = 0; i < flippers->count; i++) {
            double pivot[2], tip[2];
            const Json *f = flippers->items[i];
            if (!number_list(json_get(f, "pivot"), pivot, 2) ||
                !number_list(json_get(f, "tip"), tip, 2)) {
                load_error(ld, "flippers[%zu] needs \"pivot\" and \"tip\" as [x, y]", i);
                return;
            }
            double dx = tip[0] - pivot[0], dy = tip[1] - pivot[1];
            double length = hypot(dx, dy);
            if (!(length > 0)) {
                load_error(ld, "flippers[%zu] has its tip on its pivot", i);
                return;
            }
            t->flippers[i] = (Flipper){
                .px = pivot[0],
                .py = pivot[1],
                .length = length,
                .rest_angle = atan2(dy, dx),
                .swing_sign = dx >= 0 ? -1 : 1,
            };
        }
        t->n_flippers = (int)flippers->count;
    }
}

bool table_load(const char *path, Table *out, char *err, size_t errlen)
{
    Loader ld = {path, err, errlen, false};
    char *text = read_file(&ld);
    if (!text)
        return false;

    char parse_err[160];
    Json *root = json_parse(text, parse_err, sizeof parse_err);
    free(text);
    if (!root) {
        load_error(&ld, "%s", parse_err);
        return false;
    }

    Table t;
    memset(&t, 0, sizeof t);
    t.shot = (Shot){DEFAULT_SHOT_ANGLE, DEFAULT_SHOT_SPEED};
    read_table(&ld, root, &t);
    json_free(root);
    if (ld.failed)
        return false;
    *out = t;
    return true;
}

void flipper_direction(const Flipper *f, double lift, double *dx, double *dy)
{
    double angle = f->rest_angle + f->swing_sign * lift;
    *dx = cos(angle);
    *dy = sin(angle);
}

bool flipper_is_left(const Flipper *f)
{
    return f->swing_sign < 0;
}

void shot_velocity(const Shot *shot, double *vx, double *vy)
{
    double a = shot->angle_deg * PI / 180.0;
    *vx = shot->speed * sin(a);
    *vy = -shot->speed * cos(a);
}

/* Pushes the circle at (*x, *y) out of an obstacle whose nearest point is
 * (cx, cy) and whose own radius is cr. Returns true if it had to move. */
static bool push_out(double *x, double *y, double r, double cx, double cy, double cr)
{
    double need = r + cr + PLACE_GAP;
    double dx = *x - cx, dy = *y - cy;
    double d = hypot(dx, dy);
    if (d >= need - 1e-9)
        return false;
    if (d < 1e-6) {
        dx = 0;
        dy = -1;
        d = 1;
    }
    *x = cx + dx / d * need;
    *y = cy + dy / d * need;
    return true;
}

static double clamp(double v, double lo, double hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

/* Finds a legal position for a circle of radius r near (*x, *y). */
static bool settle(const Table *t, double *x, double *y, double r, const Bumper *circles, int n)
{
    if (2 * r > t->width || 2 * r > t->height)
        return false;
    double px = *x, py = *y;
    for (int pass = 0; pass < 16; pass++) {
        px = clamp(px, r, t->width - r);
        py = clamp(py, r, t->height - r);
        bool moved = false;
        for (int i = 0; i < n; i++)
            moved |= push_out(&px, &py, r, circles[i].x, circles[i].y, circles[i].r);
        for (int i = 0; i < t->n_flippers; i++) {
            const Flipper *f = &t->flippers[i];
            for (int s = 0; s < SWEEP_SAMPLES; s++) {
                double dx, dy;
                flipper_direction(f, FLIPPER_SWING * s / (SWEEP_SAMPLES - 1), &dx, &dy);
                double along = clamp((px - f->px) * dx + (py - f->py) * dy, 0, f->length);
                moved |= push_out(&px, &py, r, f->px + dx * along, f->py + dy * along,
                                  FLIPPER_RADIUS);
            }
        }
        if (!moved) {
            *x = px;
            *y = py;
            return true;
        }
    }
    return false;
}

bool table_place_ball(Table *t, double x, double y)
{
    if (!settle(t, &x, &y, t->ball_r, t->bumpers, t->n_bumpers))
        return false;
    t->ball_x = x;
    t->ball_y = y;
    return true;
}

bool table_place_bumper(Table *t, int index, double x, double y)
{
    if (index < 0 || index >= t->n_bumpers)
        return false;
    Bumper others[MAX_BUMPERS];
    int n = 0;
    for (int i = 0; i < t->n_bumpers; i++)
        if (i != index)
            others[n++] = t->bumpers[i];
    others[n++] = (Bumper){.x = t->ball_x, .y = t->ball_y, .r = t->ball_r};
    if (!settle(t, &x, &y, t->bumpers[index].r, others, n))
        return false;
    t->bumpers[index].x = x;
    t->bumpers[index].y = y;
    return true;
}

bool table_set_bumper_kick(Table *t, int index, double kick)
{
    if (index < 0 || index >= t->n_bumpers || isnan(kick))
        return false;
    t->bumpers[index].kick = clamp(kick, 0, BUMPER_MAX_KICK);
    return true;
}
