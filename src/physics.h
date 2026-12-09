/* Fixed-step ball physics. The same step function drives live play and the
 * shot preview (shot.h), so a shot with untouched flippers follows its preview
 * exactly. */
#ifndef PHYSICS_H
#define PHYSICS_H

#include <stdbool.h>

#include "table.h"

#define SIM_DT (1.0 / 480.0)

typedef struct {
    const Table *table;         /* read live, so layout edits apply at once */
    double x, y, vx, vy;
    bool in_play;
    bool drained;               /* the last shot ended by leaving the table */
    long steps;                 /* steps since launch */
    int hits;                   /* bumper hits since launch */
    long hit_step[MAX_BUMPERS]; /* step of each bumper's latest hit, -1 if none */
    double hit_speed[MAX_BUMPERS]; /* how fast it threw the ball off in that hit */
    bool pressed[MAX_FLIPPERS];
    double lift[MAX_FLIPPERS];  /* radians above rest, 0..FLIPPER_SWING */
    double omega[MAX_FLIPPERS]; /* signed angular velocity during this step */
} Sim;

void sim_init(Sim *sim, const Table *table);

/* Puts the ball back on its start position, at rest. Flippers keep moving. */
void sim_reset(Sim *sim);

/* Starts the table's shot from the start position. */
void sim_launch(Sim *sim);

/* Starts the given shot from (x, y) instead. */
void sim_launch_from(Sim *sim, double x, double y, const Shot *shot);

/* Advances by SIM_DT. */
void sim_step(Sim *sim);

double sim_time(const Sim *sim);

#endif
