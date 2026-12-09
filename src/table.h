/* The table layout: what the fixture describes, plus the shot being tuned.
 * All lengths are millimetres with the origin at the top left, y pointing
 * down the table towards the drain. */
#ifndef TABLE_H
#define TABLE_H

#include <stdbool.h>
#include <stddef.h>

#define MAX_BUMPERS 32
#define MAX_FLIPPERS 8

#define FLIPPER_RADIUS 6.0                 /* half the flipper's thickness */
#define FLIPPER_SWING (50.0 * 3.14159265358979323846 / 180.0)

#define SHOT_MAX_SPEED 2500.0              /* mm/s */

#define BUMPER_DEFAULT_KICK 700.0          /* mm/s; a bumper whose kick the fixture leaves out */
#define BUMPER_MAX_KICK 2500.0

typedef struct {
    double x, y, r;
    double kick;        /* mm/s: the least speed it throws the ball off at; 0 only bounces it */
} Bumper;

typedef struct {
    double px, py;      /* pivot */
    double length;      /* pivot to tip */
    double rest_angle;  /* radians, direction pivot -> tip at rest */
    int swing_sign;     /* -1 or +1: which way the angle moves as the tip rises */
} Flipper;

typedef struct {
    double angle_deg;   /* 0 = straight up the table, positive = towards the right */
    double speed;       /* mm/s; 0 simply drops the ball */
} Shot;

typedef struct {
    double width, height;
    double ball_x, ball_y, ball_r;  /* where every shot starts */
    Bumper bumpers[MAX_BUMPERS];
    int n_bumpers;
    Flipper flippers[MAX_FLIPPERS];
    int n_flippers;
    Shot shot;
} Table;

/* Reads a fixture. On failure returns false and describes the problem in err. */
bool table_load(const char *path, Table *out, char *err, size_t errlen);

/* Unit vector from pivot to tip when the flipper is raised by lift radians. */
void flipper_direction(const Flipper *f, double lift, double *dx, double *dy);

/* A flipper whose tip points right sits on the left of the table. */
bool flipper_is_left(const Flipper *f);

void shot_velocity(const Shot *shot, double *vx, double *vy);

/* Move the start position or a bumper as close to (x, y) as the table allows:
 * inside the walls and clear of bumpers, the ball and the flippers' sweep.
 * Returns false and leaves the table unchanged when no free spot is nearby. */
bool table_place_ball(Table *t, double x, double y);
bool table_place_bumper(Table *t, int index, double x, double y);

/* Sets a bumper's kick, to the nearest value from 0 to BUMPER_MAX_KICK. Returns
 * false and leaves the table unchanged for no such bumper or no such number. */
bool table_set_bumper_kick(Table *t, int index, double kick);

#endif
