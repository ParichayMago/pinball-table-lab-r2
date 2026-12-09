#include "shot.h"

#include <string.h>

void shotline_clear(ShotLine *line)
{
    line->n_points = 0;
    line->n_hits = 0;
    line->hits_seen = 0;
}

static void add_point(ShotLine *line, double x, double y)
{
    if (line->n_points == LINE_MAX_POINTS) {
        int drop = LINE_MAX_POINTS / 2;
        line->n_points -= drop;
        memmove(line->points, line->points + drop, sizeof(Point) * (size_t)line->n_points);
        int kept = 0;
        for (int i = 0; i < line->n_hits; i++) {
            if (line->hits[i].vertex < drop)
                continue;
            line->hits[kept] = line->hits[i];
            line->hits[kept].vertex -= drop;
            kept++;
        }
        line->n_hits = kept;
    }
    line->points[line->n_points++] = (Point){x, y};
}

static void add_hit(ShotLine *line, double x, double y, int bumper)
{
    /* The hit gets its own point, so its mark sits on a corner of the line
     * rather than beside a corner cut between two samples. */
    add_point(line, x, y);
    if (line->n_hits == LINE_MAX_HITS) {
        line->n_hits--;
        memmove(line->hits, line->hits + 1, sizeof(LineHit) * (size_t)line->n_hits);
    }
    line->hits[line->n_hits++] = (LineHit){
        .at = {x, y},
        .number = ++line->hits_seen,
        .bumper = bumper,
        .vertex = line->n_points - 1,
    };
}

void shotline_start(ShotLine *line, const Sim *sim)
{
    shotline_clear(line);
    add_point(line, sim->x, sim->y);
}

void shotline_record(ShotLine *line, const Sim *sim)
{
    bool hit = false;
    for (int i = 0; i < sim->table->n_bumpers; i++) {
        if (sim->hit_step[i] != sim->steps)
            continue;
        add_hit(line, sim->x, sim->y, i);
        hit = true;
    }
    if (!hit && (!sim->in_play || sim->steps % LINE_SAMPLE_STEPS == 0))
        add_point(line, sim->x, sim->y);
}

void predict_shot(const Table *table, Prediction *out)
{
    Sim sim;
    sim_init(&sim, table);
    sim_launch(&sim);
    shotline_start(&out->line, &sim);

    long max_steps = (long)(PREDICT_SECONDS / SIM_DT + 0.5);
    while (sim.in_play && sim.steps < max_steps) {
        sim_step(&sim);
        shotline_record(&out->line, &sim);
    }
    out->hits = sim.hits;
    out->drained = sim.drained;
    out->duration = sim_time(&sim);
}
