#include "shot.h"

#include <string.h>

void shotline_clear(ShotLine *line)
{
    line->n_points = 0;
    line->n_hits = 0;
    line->hits_seen = 0;
}

static void add_point(ShotLine *line, double x, double y, long step)
{
    if (line->n_points == LINE_MAX_POINTS) {
        int drop = LINE_MAX_POINTS / 2;
        line->n_points -= drop;
        memmove(line->points, line->points + drop, sizeof(Point) * (size_t)line->n_points);
        memmove(line->steps, line->steps + drop, sizeof(long) * (size_t)line->n_points);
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
    line->points[line->n_points] = (Point){x, y};
    line->steps[line->n_points++] = step;
}

static void add_hit(ShotLine *line, double x, double y, long step, int bumper, double off)
{
    /* The hit gets its own point, so its mark sits on a corner of the line
     * rather than beside a corner cut between two samples. */
    add_point(line, x, y, step);
    if (line->n_hits == LINE_MAX_HITS) {
        line->n_hits--;
        memmove(line->hits, line->hits + 1, sizeof(LineHit) * (size_t)line->n_hits);
    }
    line->hits[line->n_hits++] = (LineHit){
        .at = {x, y},
        .number = ++line->hits_seen,
        .bumper = bumper,
        .vertex = line->n_points - 1,
        .off = off,
    };
}

void shotline_start(ShotLine *line, const Sim *sim)
{
    shotline_clear(line);
    add_point(line, sim->x, sim->y, sim->steps);
}

void shotline_record(ShotLine *line, const Sim *sim)
{
    bool hit = false;
    for (int i = 0; i < sim->table->n_bumpers; i++) {
        if (sim->hit_step[i] != sim->steps)
            continue;
        add_hit(line, sim->x, sim->y, sim->steps, i, sim->hit_speed[i]);
        hit = true;
    }
    if (!hit && (!sim->in_play || sim->steps % LINE_SAMPLE_STEPS == 0))
        add_point(line, sim->x, sim->y, sim->steps);
}

bool shotline_at(const ShotLine *line, long step, Point *out)
{
    int n = line->n_points;
    if (n == 0)
        return false;
    if (step <= line->steps[0]) {
        *out = line->points[0];
        return true;
    }
    if (step >= line->steps[n - 1]) {
        *out = line->points[n - 1];
        return true;
    }
    /* The last point reached by `step`; the ball is between it and the next. */
    int lo = 0, hi = n - 1;
    while (hi - lo > 1) {
        int mid = lo + (hi - lo) / 2;
        if (line->steps[mid] <= step)
            lo = mid;
        else
            hi = mid;
    }
    Point a = line->points[lo], b = line->points[hi];
    double k = (double)(step - line->steps[lo]) / (double)(line->steps[hi] - line->steps[lo]);
    *out = (Point){a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k};
    return true;
}

static const LineHit *hit_at_vertex(const ShotLine *line, int vertex)
{
    for (int i = 0; i < line->n_hits; i++)
        if (line->hits[i].vertex == vertex)
            return &line->hits[i];
    return NULL;
}

bool shotline_parting(const ShotLine *first, const ShotLine *second, Parting *out)
{
    const ShotLine *a = first, *b = second;
    if (a->n_points == 0 || b->n_points == 0)
        return false;
    /* A line that lost its beginning is compared from where it now starts. */
    long from = a->steps[0] > b->steps[0] ? a->steps[0] : b->steps[0];
    int i = 0, j = 0, shared = 0;
    while (i < a->n_points && a->steps[i] < from)
        i++;
    while (j < b->n_points && b->steps[j] < from)
        j++;
    int ha = 0, hb = 0; /* each line's next hit at or after its current point */
    while (i < a->n_points && j < b->n_points && a->steps[i] == b->steps[j] &&
           a->points[i].x == b->points[j].x && a->points[i].y == b->points[j].y) {
        while (ha < a->n_hits && a->hits[ha].vertex < i)
            ha++;
        while (hb < b->n_hits && b->hits[hb].vertex < j)
            hb++;
        /* A bumper both struck here, on the same spot, parts them itself if it
         * threw one off faster than the other. */
        if (ha < a->n_hits && hb < b->n_hits && a->hits[ha].vertex == i &&
            b->hits[hb].vertex == j && a->hits[ha].bumper == b->hits[hb].bumper &&
            a->hits[ha].off != b->hits[hb].off) {
            *out = (Parting){a->points[i], a->steps[i], a->hits[ha].bumper, STRUCK_ALIKE};
            return true;
        }
        i++;
        j++;
        shared++;
    }
    if (i == a->n_points || j == b->n_points || shared == 0)
        return false;

    /* Each line's next point is where it went from the shared path. Whichever
     * came first is what parted them, if it was a bumper being struck. */
    const LineHit *hit_a = a->steps[i] <= b->steps[j] ? hit_at_vertex(a, i) : NULL;
    const LineHit *hit_b = b->steps[j] <= a->steps[i] ? hit_at_vertex(b, j) : NULL;
    if (hit_a) {
        *out = (Parting){hit_a->at, a->steps[i], hit_a->bumper, hit_b ? STRUCK_BOTH : STRUCK_FIRST};
    } else if (hit_b) {
        *out = (Parting){hit_b->at, b->steps[j], hit_b->bumper, STRUCK_SECOND};
    } else {
        *out = (Parting){a->points[i - 1], a->steps[i - 1], -1, STRUCK_NEITHER};
    }
    return true;
}

static unsigned pressed_flippers(const Sim *sim)
{
    unsigned pressed = 0;
    for (int i = 0; i < sim->table->n_flippers; i++)
        if (sim->pressed[i])
            pressed |= 1u << i;
    return pressed;
}

void inputs_start(ShotInputs *in, const Sim *sim, const Shot *shot)
{
    in->x = sim->x;
    in->y = sim->y;
    in->shot = *shot;
    memcpy(in->lift, sim->lift, sizeof in->lift);
    in->flips[0].step = sim->steps;
    in->flips[0].pressed = pressed_flippers(sim);
    in->n_flips = 1;
}

void inputs_record(ShotInputs *in, const Sim *sim)
{
    unsigned pressed = pressed_flippers(sim);
    if (pressed == in->flips[in->n_flips - 1].pressed || in->n_flips == INPUTS_MAX_FLIPS)
        return;
    in->flips[in->n_flips].step = sim->steps;
    in->flips[in->n_flips].pressed = pressed;
    in->n_flips++;
}

void inputs_launch(const ShotInputs *in, Sim *sim)
{
    sim_launch_from(sim, in->x, in->y, &in->shot);
    memcpy(sim->lift, in->lift, sizeof sim->lift);
    inputs_apply(in, sim);
}

void inputs_apply(const ShotInputs *in, Sim *sim)
{
    unsigned pressed = in->flips[0].pressed;
    for (int i = 1; i < in->n_flips && in->flips[i].step <= sim->steps; i++)
        pressed = in->flips[i].pressed;
    for (int i = 0; i < sim->table->n_flippers; i++)
        sim->pressed[i] = (pressed >> i) & 1u;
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
