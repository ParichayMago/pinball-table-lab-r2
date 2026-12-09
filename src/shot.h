/* The line a shot draws on the table, with its bumper hits numbered in the
 * order they happened, and the preview of the shot about to be played. Live
 * play and the preview record their lines the same way, so they can be laid
 * over each other. */
#ifndef SHOT_H
#define SHOT_H

#include "physics.h"

#define LINE_SAMPLE_STEPS 4     /* steps between points along the line */
#define LINE_MAX_POINTS 4096
#define LINE_MAX_HITS 128

#define PREDICT_SECONDS 8.0

typedef struct {
    double x, y;
} Point;

typedef struct {
    Point at;    /* ball centre when it struck the bumper */
    int number;  /* 1 for the shot's first hit, 2 for the next, ... */
    int bumper;  /* index into the table's bumpers */
    int vertex;  /* index of this hit's point on the line */
} LineHit;

typedef struct {
    Point points[LINE_MAX_POINTS];
    int n_points;
    LineHit hits[LINE_MAX_HITS];
    int n_hits;
    int hits_seen;  /* all hits so far; more than n_hits once old ones are dropped */
} ShotLine;

typedef struct {
    ShotLine line;
    int hits;         /* bumper hits */
    bool drained;     /* false: still in play at the time limit */
    double duration;  /* seconds */
} Prediction;

void shotline_clear(ShotLine *line);

/* Begins a line at the ball's position; call right after sim_launch. */
void shotline_start(ShotLine *line, const Sim *sim);

/* Call after every sim_step of a shot, including the step that ends it. Each
 * bumper struck in that step becomes a numbered hit on the line. A rally that
 * outgrows the line keeps its most recent part and the hits on it. */
void shotline_record(ShotLine *line, const Sim *sim);

/* Plays the table's shot with the flippers at rest. */
void predict_shot(const Table *table, Prediction *out);

#endif
