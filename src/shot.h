/* The line a shot draws on the table, with its bumper hits numbered in the
 * order they happened, and the preview of the shot about to be played. Live
 * play and the preview record their lines the same way, so they can be laid
 * over each other. Also what went into a shot, so it can be played again. */
#ifndef SHOT_H
#define SHOT_H

#include "physics.h"

#define LINE_SAMPLE_STEPS 4     /* steps between points along the line */
#define LINE_MAX_POINTS 4096
#define LINE_MAX_HITS 128

#define PREDICT_SECONDS 8.0

#define INPUTS_MAX_FLIPS 256

typedef struct {
    double x, y;
} Point;

typedef struct {
    Point at;    /* ball centre when it struck the bumper */
    int number;  /* 1 for the shot's first hit, 2 for the next, ... */
    int bumper;  /* index into the table's bumpers */
    int vertex;  /* index of this hit's point on the line */
    double off;  /* mm/s: how fast the bumper threw the ball off */
} LineHit;

typedef struct {
    Point points[LINE_MAX_POINTS];
    long steps[LINE_MAX_POINTS];  /* steps after launch at which each point was reached */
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

/* Everything besides the layout that decides how a shot goes: where it starts,
 * how it is aimed and what the flippers do during it. Recorded from one shot,
 * it plays that shot again on whatever the table has become since; on an
 * unchanged table the ball takes exactly the same path. */
typedef struct {
    double x, y;                /* start */
    Shot shot;
    double lift[MAX_FLIPPERS];  /* each flipper as the ball left */
    struct {
        long step;              /* from this step of the shot on... */
        unsigned pressed;       /* ...these flippers are held: bit i for flipper i */
    } flips[INPUTS_MAX_FLIPS];
    int n_flips;
} ShotInputs;

/* Begins recording a shot; call right after launching it, with the shot fired. */
void inputs_start(ShotInputs *in, const Sim *sim, const Shot *shot);

/* Call before every sim_step of the shot: notes each flipper pressed or let go
 * since the step before. Changes past INPUTS_MAX_FLIPS are not kept. */
void inputs_record(ShotInputs *in, const Sim *sim);

/* Launches the recorded shot on the sim's table as it is now: from the
 * recorded start, with the flippers put where they were. */
void inputs_launch(const ShotInputs *in, Sim *sim);

/* Call before every sim_step of a shot begun with inputs_launch: holds the
 * flippers as they were held at this step of the recorded shot. */
void inputs_apply(const ShotInputs *in, Sim *sim);

void shotline_clear(ShotLine *line);

/* Begins a line at the ball's position; call right after sim_launch. */
void shotline_start(ShotLine *line, const Sim *sim);

/* Call after every sim_step of a shot, including the step that ends it. Each
 * bumper struck in that step becomes a numbered hit on the line. A rally that
 * outgrows the line keeps its most recent part and the hits on it. */
void shotline_record(ShotLine *line, const Sim *sim);

/* Where the shot's ball was `step` steps after its launch, for playing the line
 * back in time with another shot. Before the line's first point or after its
 * last, that point. Returns false when the line is empty. */
bool shotline_at(const ShotLine *line, long step, Point *out);

typedef enum {
    STRUCK_NEITHER,
    STRUCK_FIRST,
    STRUCK_SECOND,
    STRUCK_BOTH,   /* each on a spot of its own */
    STRUCK_ALIKE   /* both on the same spot, and it threw them off at different speeds */
} Struck;

/* Where one shot leaves the path of another that began the same way. */
typedef struct {
    Point at;       /* the spot: where a bumper was struck by one of them and not,
                     * or not in the same way, by the other, or threw the two off
                     * differently; failing that, the last point both lines share */
    long step;      /* steps after launch */
    int bumper;     /* that bumper's index, or -1 when no bumper was struck there */
    Struck struck;  /* which of the two shots struck it */
} Parting;

/* Follows two lines from the start for as long as they are the same. Returns
 * false if neither has left the other by the end of the shorter one, which is
 * also the answer while one of them is still being played. Returns false too
 * when the lines share no point at all, as after a rally that outgrew them. */
bool shotline_parting(const ShotLine *first, const ShotLine *second, Parting *out);

/* Plays the table's shot with the flippers at rest. */
void predict_shot(const Table *table, Prediction *out);

#endif
