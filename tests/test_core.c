/* Checks for fixture loading, placement rules and physics. No display needed.
 * Usage: test_core fixtures/table.json */
#define _POSIX_C_SOURCE 200809L /* mkstemp, fdopen */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "shot.h"

static int failures;
static const char *fixture_path;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            printf("  FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);       \
            failures++;                                                      \
        }                                                                    \
    } while (0)

#define CHECK_NEAR(a, b, tol) CHECK(fabs((a) - (b)) <= (tol))

static Table stock(void)
{
    Table t;
    char err[256];
    if (!table_load(fixture_path, &t, err, sizeof err)) {
        printf("cannot load the fixture: %s\n", err);
        exit(1);
    }
    return t;
}

/* A bare table: walls only, ball in the middle. */
static Table empty_table(void)
{
    Table t = stock();
    t.n_bumpers = 0;
    t.n_flippers = 0;
    t.ball_x = 180;
    t.ball_y = 300;
    return t;
}

static void run_for(Sim *sim, double seconds)
{
    long steps = (long)(seconds / SIM_DT + 0.5);
    for (long i = 0; i < steps; i++)
        sim_step(sim);
}

static bool load_text(const char *text, Table *t, char *err, size_t errlen)
{
    char path[] = "/tmp/pinball-lab-test-XXXXXX";
    int fd = mkstemp(path);
    if (fd < 0) {
        perror("mkstemp");
        exit(1);
    }
    FILE *f = fdopen(fd, "w");
    fputs(text, f);
    fclose(f);
    bool ok = table_load(path, t, err, errlen);
    remove(path);
    return ok;
}

static void test_loads_fixture(void)
{
    Table t = stock();
    CHECK(t.width == 360 && t.height == 600);
    CHECK(t.ball_x == 325 && t.ball_y == 540 && t.ball_r == 8);
    CHECK(t.n_bumpers == 3);
    CHECK(t.bumpers[2].x == 160 && t.bumpers[2].y == 245 && t.bumpers[2].r == 22);
    for (int i = 0; i < t.n_bumpers; i++)
        CHECK(t.bumpers[i].kick == BUMPER_DEFAULT_KICK);
    CHECK(t.n_flippers == 2);
    CHECK(flipper_is_left(&t.flippers[0]) && !flipper_is_left(&t.flippers[1]));

    /* Rest pose reproduces the fixture's tips; raising a flipper lifts its tip. */
    double tips[2][2] = {{152, 535}, {208, 535}};
    for (int i = 0; i < 2; i++) {
        const Flipper *f = &t.flippers[i];
        double dx, dy;
        flipper_direction(f, 0, &dx, &dy);
        CHECK_NEAR(f->px + dx * f->length, tips[i][0], 1e-9);
        CHECK_NEAR(f->py + dy * f->length, tips[i][1], 1e-9);
        flipper_direction(f, FLIPPER_SWING, &dx, &dy);
        CHECK(f->py + dy * f->length < f->py);
        CHECK(fabs(f->px + dx * f->length - 180) < fabs(f->px - 180));
    }
}

#define BARE_TABLE \
    "\"width\": 360, \"height\": 600, \"ball\": {\"x\": 50, \"y\": 50, \"radius\": 8}"

static void test_loads_bumper_kicks(void)
{
    /* A bumper may name its own kick after its radius; the others get the
     * stock one. */
    Table t;
    char err[256] = "";
    CHECK(load_text("{" BARE_TABLE ", \"bumpers\": [[100, 200, 22, 1250.5], [200, 200, 22],"
                    " [300, 200, 22, 0]]}",
                    &t, err, sizeof err));
    CHECK(t.n_bumpers == 3);
    CHECK(t.bumpers[0].kick == 1250.5 && t.bumpers[0].r == 22);
    CHECK(t.bumpers[1].kick == BUMPER_DEFAULT_KICK);
    CHECK(t.bumpers[2].kick == 0);

    /* Set from the window, a kick stays within what a bumper can do. */
    CHECK(table_set_bumper_kick(&t, 1, 940) && t.bumpers[1].kick == 940);
    CHECK(table_set_bumper_kick(&t, 1, 1e9) && t.bumpers[1].kick == BUMPER_MAX_KICK);
    CHECK(table_set_bumper_kick(&t, 1, -3) && t.bumpers[1].kick == 0);
    CHECK(t.bumpers[0].kick == 1250.5 && t.bumpers[2].kick == 0);
    Table before = t;
    CHECK(!table_set_bumper_kick(&t, 3, 500) && !table_set_bumper_kick(&t, -1, 500));
    CHECK(!table_set_bumper_kick(&t, 1, NAN));
    CHECK(memcmp(&t, &before, sizeof t) == 0);
}

static void test_rejects_bad_fixtures(void)
{
    static const struct {
        const char *text, *expect;
    } cases[] = {
        {"{\"width\": 360, \"height\": 600", "line 1"},
        {"[1, 2]", "JSON object"},
        {"{\"width\": 360, \"ball\": {\"x\": 1, \"y\": 1, \"radius\": 1}}", "\"height\""},
        {"{\"units\": \"in\", \"width\": 360, \"height\": 600,"
         " \"ball\": {\"x\": 50, \"y\": 50, \"radius\": 8}}",
         "\"units\""},
        {"{\"width\": 360, \"height\": 600, \"ball\": {\"x\": 50, \"y\": 50}}", "\"radius\""},
        {"{\"width\": 360, \"height\": 600, \"ball\": {\"x\": 500, \"y\": 50, \"radius\": 8}}",
         "inside the table"},
        {"{\"width\": 360, \"height\": 600, \"ball\": {\"x\": 50, \"y\": 50, \"radius\": 8},"
         " \"bumpers\": [[1, 2, 3], [4, 5]]}",
         "bumpers[1]"},
        {"{" BARE_TABLE ", \"bumpers\": [[1, 2, 3, 700, 5]]}", "bumpers[0]"},
        {"{" BARE_TABLE ", \"bumpers\": [[1, 2, 3, \"hard\"]]}", "bumpers[0]"},
        {"{" BARE_TABLE ", \"bumpers\": [[1, 2, 3], [1, 2, 3, -1]]}",
         "bumpers[1] must have a kick"},
        {"{" BARE_TABLE ", \"bumpers\": [[1, 2, 3, 2501]]}", "bumpers[0] must have a kick"},
        {"{\"width\": 360, \"height\": 600, \"ball\": {\"x\": 50, \"y\": 50, \"radius\": 8},"
         " \"flippers\": [{\"pivot\": [1, 2], \"tip\": [1, 2]}]}",
         "flippers[0]"},
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        Table t;
        char err[256] = "";
        bool ok = load_text(cases[i].text, &t, err, sizeof err);
        CHECK(!ok);
        if (!strstr(err, cases[i].expect)) {
            printf("  FAILED case %zu: message \"%s\" lacks \"%s\"\n", i, err, cases[i].expect);
            failures++;
        }
    }

    Table t;
    char err[256] = "";
    CHECK(!table_load("/nonexistent/table.json", &t, err, sizeof err));
    CHECK(strstr(err, "/nonexistent/table.json") != NULL);

    /* Bumpers and flippers are optional. */
    CHECK(load_text("{\"width\": 100, \"height\": 200,"
                    " \"ball\": {\"x\": 50, \"y\": 50, \"radius\": 8}}",
                    &t, err, sizeof err));
    CHECK(t.n_bumpers == 0 && t.n_flippers == 0);
}

static void test_shot_direction(void)
{
    double vx, vy;
    shot_velocity(&(Shot){0, 1000}, &vx, &vy);
    CHECK_NEAR(vx, 0, 1e-9);
    CHECK_NEAR(vy, -1000, 1e-9);
    shot_velocity(&(Shot){90, 1000}, &vx, &vy);
    CHECK_NEAR(vx, 1000, 1e-9);
    CHECK_NEAR(vy, 0, 1e-9);
    shot_velocity(&(Shot){-30, 1000}, &vx, &vy);
    CHECK(vx < 0 && vy < 0);
}

static void test_drop_drains_on_time(void)
{
    Table t = empty_table();
    t.shot = (Shot){0, 0};
    Sim sim;
    sim_init(&sim, &t);
    CHECK(!sim.in_play);
    run_for(&sim, 0.5);
    CHECK(sim.y == 300); /* a waiting ball does not fall */

    sim_launch(&sim);
    run_for(&sim, 5);
    CHECK(!sim.in_play && sim.drained);
    /* Free fall of 300 mm plus one radius at 1100 mm/s^2. */
    CHECK_NEAR(sim_time(&sim), sqrt(2 * 308.0 / 1100.0), 0.01);
    CHECK(sim.hits == 0);
}

static void test_walls_keep_the_ball_in(void)
{
    Table t = empty_table();
    t.shot = (Shot){60, 2500};
    Sim sim;
    sim_init(&sim, &t);
    sim_launch(&sim);
    bool touched_right = false, touched_top = false;
    while (sim.in_play && sim_time(&sim) < 20) {
        sim_step(&sim);
        CHECK(sim.x >= t.ball_r - 1e-9 && sim.x <= t.width - t.ball_r + 1e-9);
        CHECK(sim.y >= t.ball_r - 1e-9);
        touched_right |= sim.x >= t.width - t.ball_r - 1e-9;
        touched_top |= sim.y <= t.ball_r + 1e-9;
        if (failures)
            return;
    }
    CHECK(touched_right && touched_top);
    CHECK(sim.drained);
}

static void test_wall_bounce_loses_speed(void)
{
    Table t = empty_table();
    t.shot = (Shot){90, 1000};
    Sim sim;
    sim_init(&sim, &t);
    sim_launch(&sim);
    while (sim.vx > 0 && sim.in_play)
        sim_step(&sim);
    CHECK(sim.in_play);
    CHECK(sim.vx < -300 && sim.vx > -900);
}

static void test_bumper_kicks(void)
{
    Table t = empty_table();
    t.n_bumpers = 1;
    t.bumpers[0] = (Bumper){180, 150, 22, BUMPER_DEFAULT_KICK};
    t.shot = (Shot){0, 700};
    Sim sim;
    sim_init(&sim, &t);
    sim_launch(&sim);
    while (sim.hits == 0 && sim.in_play)
        sim_step(&sim);
    CHECK(sim.hits == 1);
    CHECK(sim.hit_step[0] == sim.steps);
    /* It arrives slowly, having climbed 120 mm, and leaves at kick speed. */
    CHECK(sim.vy >= 690);
    CHECK_NEAR(hypot(sim.x - 180, sim.y - 150), 30, 1e-6);
}

/* A ball sent straight up at `speed` from 120 mm below a lone bumper with the
 * given kick: how fast it comes back down off it. */
static double thrown_off(double kick, double speed)
{
    Table t = empty_table();
    t.n_bumpers = 1;
    t.bumpers[0] = (Bumper){180, 150, 22, kick};
    t.shot = (Shot){0, speed};
    Sim sim;
    sim_init(&sim, &t);
    sim_launch(&sim);
    while (sim.hits == 0 && sim.in_play)
        sim_step(&sim);
    CHECK(sim.hits == 1 && sim.vx == 0);
    CHECK_NEAR(sim.hit_speed[0], sim.vy, 1e-9);
    return sim.hit_speed[0];
}

static void test_each_bumper_has_its_own_kick(void)
{
    /* A slow ball, here arriving at about 475 mm/s, leaves at the kick of the
     * bumper it struck. */
    CHECK(thrown_off(700, 700) == 700);
    CHECK(thrown_off(1200, 700) == 1200);
    CHECK(thrown_off(500, 700) == 500);
    /* With too little kick to matter it bounces off, a little slower than it
     * came; so does a fast ball, which no kick slows. */
    double bounce = thrown_off(0, 700);
    CHECK(bounce > 400 && bounce < 475);
    CHECK(thrown_off(300, 700) == bounce);
    double fast = thrown_off(700, 2000);
    CHECK(fast > 1700 && fast < 2000);
    CHECK(thrown_off(0, 2000) == fast && thrown_off(1500, 2000) == fast);

    /* On the stock table, only the kicks of the bumpers a shot strikes, and
     * only from the first of them on, make any difference to it. */
    Table t = stock();
    static Prediction stock_shot, kicked;
    predict_shot(&t, &stock_shot);
    CHECK(stock_shot.line.n_hits >= 2);
    const LineHit first = stock_shot.line.hits[0];
    CHECK(first.off == BUMPER_DEFAULT_KICK);

    Table harder = t;
    CHECK(table_set_bumper_kick(&harder, first.bumper, 900));
    predict_shot(&harder, &kicked);
    CHECK(kicked.line.hits[0].bumper == first.bumper && kicked.line.hits[0].off == 900);
    CHECK(kicked.line.hits[0].at.x == first.at.x && kicked.line.hits[0].at.y == first.at.y);
    CHECK(kicked.line.hits[0].vertex == first.vertex);
    CHECK(memcmp(kicked.line.points, stock_shot.line.points,
                 sizeof(Point) * (size_t)(first.vertex + 1)) == 0);
    Point a = stock_shot.line.points[first.vertex + 1], b = kicked.line.points[first.vertex + 1];
    CHECK(a.x != b.x || a.y != b.y);
    CHECK(kicked.duration != stock_shot.duration);

    Table aside = t;
    CHECK(table_place_bumper(&aside, 2, 40, 40));
    predict_shot(&aside, &stock_shot);
    for (int i = 0; i < stock_shot.line.n_hits; i++)
        CHECK(stock_shot.line.hits[i].bumper != 2);
    CHECK(table_set_bumper_kick(&aside, 2, 2000));
    predict_shot(&aside, &kicked);
    CHECK(kicked.line.n_points == stock_shot.line.n_points);
    CHECK(memcmp(kicked.line.points, stock_shot.line.points,
                 sizeof(Point) * (size_t)stock_shot.line.n_points) == 0);
}

static void test_preview_is_what_plays(void)
{
    Table t = stock();
    static Prediction first, second;
    predict_shot(&t, &first);
    predict_shot(&t, &second);
    CHECK(first.line.n_points == second.line.n_points && first.hits == second.hits);
    CHECK(memcmp(first.line.points, second.line.points,
                 sizeof(Point) * (size_t)first.line.n_points) == 0);
    CHECK(first.duration == second.duration);
    CHECK(first.hits > 0);       /* the stock shot is aimed at the bumpers */
    CHECK(first.drained);
    CHECK(first.line.points[0].x == t.ball_x && first.line.points[0].y == t.ball_y);

    /* Live play with untouched flippers lands on every preview point. */
    Sim sim;
    sim_init(&sim, &t);
    sim_launch(&sim);
    int next = 1;
    while (sim.in_play) {
        int hits_before = sim.hits;
        sim_step(&sim);
        if (sim.hits > hits_before || !sim.in_play || sim.steps % LINE_SAMPLE_STEPS == 0) {
            CHECK(next < first.line.n_points);
            CHECK(sim.x == first.line.points[next].x && sim.y == first.line.points[next].y);
            next++;
            if (failures)
                return;
        }
    }
    CHECK(next == first.line.n_points);
    CHECK(sim.hits == first.hits);
    CHECK_NEAR(sim_time(&sim), first.duration, 1e-12);

    /* The ball goes back to where it started, ready for the same shot. */
    sim_reset(&sim);
    CHECK(sim.x == t.ball_x && sim.y == t.ball_y && !sim.in_play);
}

static void test_hits_are_numbered_in_order(void)
{
    Table t = stock();
    static Prediction preview;
    predict_shot(&t, &preview);
    const ShotLine *line = &preview.line;
    CHECK(line->n_hits == preview.hits && line->hits_seen == preview.hits);
    CHECK(line->n_hits >= 2);

    /* Replay the shot and note which bumper was struck when. */
    Sim sim;
    sim_init(&sim, &t);
    sim_launch(&sim);
    int seen = 0;
    while (sim.in_play && !failures) {
        sim_step(&sim);
        for (int b = 0; b < t.n_bumpers; b++) {
            if (sim.hit_step[b] != sim.steps)
                continue;
            CHECK(seen < line->n_hits);
            const LineHit *hit = &line->hits[seen++];
            CHECK(hit->number == seen);
            CHECK(hit->bumper == b);
            CHECK(hit->at.x == sim.x && hit->at.y == sim.y);
        }
    }
    CHECK(seen == line->n_hits);

    /* Each mark is a corner of the line, beside the bumper it names. */
    int last_vertex = 0;
    for (int i = 0; i < line->n_hits; i++) {
        const LineHit *hit = &line->hits[i];
        const Bumper *b = &t.bumpers[hit->bumper];
        CHECK(hit->vertex > last_vertex && hit->vertex < line->n_points);
        last_vertex = hit->vertex;
        CHECK(line->points[hit->vertex].x == hit->at.x && line->points[hit->vertex].y == hit->at.y);
        CHECK_NEAR(hypot(hit->at.x - b->x, hit->at.y - b->y), b->r + t.ball_r, 1e-6);
    }

    /* Swapping two bumpers' places swaps which one is reached first. */
    int first = line->hits[0].bumper, other = (first + 1) % t.n_bumpers;
    Bumper swap = t.bumpers[first];
    t.bumpers[first] = t.bumpers[other];
    t.bumpers[other] = swap;
    predict_shot(&t, &preview);
    CHECK(preview.line.hits[0].number == 1 && preview.line.hits[0].bumper == other);
}

static void test_long_rally_keeps_recent_hits(void)
{
    Table t = empty_table();
    t.n_bumpers = 2;
    Sim sim;
    sim_init(&sim, &t);
    sim.in_play = true;
    static ShotLine line;
    shotline_start(&line, &sim);

    /* A made-up rally: a bumper struck every 100 steps, for far longer than
     * the line can hold. */
    int total = 0;
    for (long step = 1; step <= 5L * LINE_MAX_POINTS * LINE_SAMPLE_STEPS; step++) {
        sim.steps = step;
        sim.x = (double)step;
        if (step % 100 == 0)
            sim.hit_step[++total % 2] = step;
        shotline_record(&line, &sim);
    }
    CHECK(line.n_points > LINE_MAX_POINTS / 2 && line.n_points <= LINE_MAX_POINTS);
    CHECK(line.hits_seen == total);
    CHECK(line.n_hits > 0 && line.n_hits <= LINE_MAX_HITS);
    CHECK(line.hits[0].number > 1);                       /* the oldest are gone */
    CHECK(line.hits[line.n_hits - 1].number == total);    /* numbering carries on */
    for (int i = 0; i < line.n_hits && !failures; i++) {
        const LineHit *hit = &line.hits[i];
        CHECK(hit->number == line.hits[0].number + i);
        CHECK(hit->bumper == hit->number % 2);
        CHECK(hit->vertex >= 0 && hit->vertex < line.n_points);
        CHECK(line.points[hit->vertex].x == hit->at.x);
        CHECK(hit->at.x == hit->number * 100.0);
    }

    /* Hits arriving faster than marks can be kept: the newest stay. */
    shotline_start(&line, &sim);
    CHECK(line.n_points == 1 && line.n_hits == 0 && line.hits_seen == 0);
    for (long step = 1; step <= 3 * LINE_MAX_HITS; step++) {
        sim.steps = step;
        sim.hit_step[0] = step;
        shotline_record(&line, &sim);
    }
    CHECK(line.n_hits == LINE_MAX_HITS);
    CHECK(line.hits[0].number == 2 * LINE_MAX_HITS + 1);
    CHECK(line.hits[LINE_MAX_HITS - 1].number == 3 * LINE_MAX_HITS);
}

static void test_line_plays_back_in_time(void)
{
    static ShotLine line;
    Point at;
    shotline_clear(&line);
    CHECK(!shotline_at(&line, 0, &at));

    /* Every step of a recorded shot is found again on its line: exactly at the
     * line's own points, and between them to within the corner the line cuts
     * where the ball bounced off a wall or a flipper. */
    Table t = stock();
    Sim sim;
    sim_init(&sim, &t);
    sim_launch(&sim);
    shotline_start(&line, &sim);
    enum { MAX_FLOWN = 8 * 480 };  /* PREDICT_SECONDS of steps: the stock shot drains sooner */
    static Point flown[MAX_FLOWN + 1];
    flown[0] = (Point){sim.x, sim.y};
    while (sim.in_play && sim.steps < MAX_FLOWN) {
        sim_step(&sim);
        shotline_record(&line, &sim);
        flown[sim.steps] = (Point){sim.x, sim.y};
    }
    long last = sim.steps;
    CHECK(!sim.in_play);
    CHECK(line.n_hits >= 2);
    CHECK(line.steps[0] == 0 && line.steps[line.n_points - 1] == last);
    for (long step = 0; step <= last && !failures; step++) {
        CHECK(shotline_at(&line, step, &at));
        CHECK_NEAR(hypot(at.x - flown[step].x, at.y - flown[step].y), 0, 3.0);
        if (step % LINE_SAMPLE_STEPS == 0)
            CHECK(at.x == flown[step].x && at.y == flown[step].y);
    }

    /* Outside the shot's time the ball waits at the start and rests at the end. */
    CHECK(shotline_at(&line, -5, &at) && at.x == t.ball_x && at.y == t.ball_y);
    CHECK(shotline_at(&line, last + 1000, &at));
    CHECK(at.x == flown[last].x && at.y == flown[last].y);

    /* A rally that outgrew its line plays back the part that was kept. */
    t = empty_table();
    sim_init(&sim, &t);
    sim.in_play = true;
    shotline_start(&line, &sim);
    long steps = 3L * LINE_MAX_POINTS * LINE_SAMPLE_STEPS;
    for (long step = 1; step <= steps; step++) {
        sim.steps = step;
        sim.x = (double)step;
        shotline_record(&line, &sim);
    }
    CHECK(line.steps[0] > 0 && line.steps[line.n_points - 1] == steps);
    CHECK(shotline_at(&line, 0, &at) && at.x == (double)line.steps[0]);
    CHECK(shotline_at(&line, steps - 6, &at) && at.x == (double)(steps - 6));
}

/* Plays the recorded shot again on the table as it is, recording it afresh.
 * Returns how many steps it took and fills flown with the ball's position
 * after each one. */
static long play_again(const Table *t, const ShotInputs *in, ShotInputs *again, Point *flown,
                       long max_steps, int *hits)
{
    Sim sim;
    sim_init(&sim, t);
    /* Whatever the flippers were doing before must not carry into the shot. */
    sim.lift[1] = FLIPPER_SWING / 3;
    sim.pressed[1] = true;
    inputs_launch(in, &sim);
    inputs_start(again, &sim, &in->shot);
    while (sim.in_play && sim.steps < max_steps) {
        inputs_apply(in, &sim);
        inputs_record(again, &sim);
        sim_step(&sim);
        flown[sim.steps] = (Point){sim.x, sim.y};
    }
    *hits = sim.hits;
    return sim.in_play ? -1 : sim.steps;
}

static void test_recorded_shot_plays_again(void)
{
    enum { MAX_STEPS = 8 * 480 };
    static Point first[MAX_STEPS + 1], second[MAX_STEPS + 1];
    static ShotInputs in, again, unflipped;

    /* The stock shot, with the left flipper already half raised as it leaves
     * and both flippers worked while it is in play. */
    Table t = stock();
    Sim sim;
    sim_init(&sim, &t);
    sim.pressed[0] = true;
    run_for(&sim, FLIPPER_SWING / 24.0 / 2);
    CHECK(sim.lift[0] > 0 && sim.lift[0] < FLIPPER_SWING);
    sim_launch(&sim);
    inputs_start(&in, &sim, &t.shot);
    while (sim.in_play && sim.steps < MAX_STEPS) {
        sim.pressed[0] = sim.steps < 300 || (sim.steps >= 700 && sim.steps < 760);
        sim.pressed[1] = sim.steps >= 500;
        inputs_record(&in, &sim);
        sim_step(&sim);
        first[sim.steps] = (Point){sim.x, sim.y};
    }
    long steps = sim.steps;
    int hits = sim.hits, again_hits;
    CHECK(!sim.in_play);
    CHECK(in.n_flips == 5);
    CHECK(in.x == t.ball_x && in.y == t.ball_y);

    /* Played again on the same layout it takes the same path to the last
     * step, wherever the ball and the aim have been moved to meanwhile. */
    Table now = t;
    CHECK(table_place_ball(&now, 120, 300));
    now.shot = (Shot){40, 300};
    CHECK(play_again(&now, &in, &again, second, MAX_STEPS, &again_hits) == steps);
    CHECK(again_hits == hits);
    CHECK(memcmp(first + 1, second + 1, sizeof(Point) * (size_t)steps) == 0);
    CHECK(again.n_flips == in.n_flips && again.x == in.x && again.y == in.y);
    CHECK(memcmp(again.flips, in.flips, sizeof in.flips[0] * (size_t)in.n_flips) == 0);
    CHECK(memcmp(again.lift, in.lift, sizeof in.lift) == 0);

    /* The flips were part of that: without them the shot goes another way. */
    sim_init(&sim, &t);
    sim_launch(&sim);
    inputs_start(&unflipped, &sim, &t.shot);
    CHECK(unflipped.n_flips == 1 && unflipped.flips[0].pressed == 0);
    long plain = play_again(&t, &unflipped, &again, second, MAX_STEPS, &again_hits);
    CHECK(plain > 0);
    CHECK(plain != steps || memcmp(first + 1, second + 1, sizeof(Point) * (size_t)steps) != 0);

    /* On a changed layout the same shot shows what the change did: the same
     * path up to the bumper that moved, another from there. */
    CHECK(table_place_bumper(&now, 1, 228, 190));
    long moved = play_again(&now, &in, &again, second, MAX_STEPS, &again_hits);
    CHECK(moved > 0);
    long same = 0;
    while (same < steps && same < moved && first[same + 1].x == second[same + 1].x &&
           first[same + 1].y == second[same + 1].y)
        same++;
    CHECK(same > 100 && same < steps);

    /* More flips than can be kept: the shot still records and plays. */
    sim_init(&sim, &t);
    sim_launch(&sim);
    inputs_start(&in, &sim, &t.shot);
    for (long step = 0; step < 3 * INPUTS_MAX_FLIPS; step++) {
        sim.steps = step;
        sim.pressed[0] = step % 2;
        inputs_record(&in, &sim);
    }
    CHECK(in.n_flips == INPUTS_MAX_FLIPS);
    sim.steps = 3 * INPUTS_MAX_FLIPS;
    inputs_apply(&in, &sim);
    CHECK(sim.pressed[0] == (INPUTS_MAX_FLIPS - 1) % 2);
}

/* Plays the table's shot with the flippers at rest, for at most `seconds`. */
static void play_line(const Table *t, ShotLine *line, double seconds)
{
    Sim sim;
    sim_init(&sim, t);
    sim_launch(&sim);
    shotline_start(line, &sim);
    while (sim.in_play && sim_time(&sim) < seconds) {
        sim_step(&sim);
        shotline_record(line, &sim);
    }
}

static void test_finds_where_shots_part(void)
{
    static ShotLine saved, again, part;
    Parting p;

    /* The same shot on the same table never leaves its own line, nor does a
     * shot that was stopped part-way, or one still being played. */
    Table t = stock();
    play_line(&t, &saved, 10);
    play_line(&t, &again, 10);
    CHECK(saved.n_hits >= 2);
    CHECK(!shotline_parting(&saved, &again, &p));
    play_line(&t, &part, 0.3);
    CHECK(part.n_points > 10 && part.n_points < saved.n_points);
    CHECK(!shotline_parting(&saved, &part, &p) && !shotline_parting(&part, &saved, &p));
    shotline_clear(&part);
    CHECK(!shotline_parting(&saved, &part, &p));

    /* Take away the bumper the shot struck first: the two part where the
     * saved shot struck it, and that bumper is named. */
    const LineHit first = saved.hits[0];
    Table moved = t;
    CHECK(table_place_bumper(&moved, first.bumper, 300, 60));
    play_line(&moved, &again, 10);
    CHECK(shotline_parting(&saved, &again, &p));
    CHECK(p.struck == STRUCK_FIRST && p.bumper == first.bumper);
    CHECK(p.at.x == first.at.x && p.at.y == first.at.y);
    CHECK(p.step == saved.steps[first.vertex]);
    /* The other way about, the second shot is the one that struck it. */
    CHECK(shotline_parting(&again, &saved, &p));
    CHECK(p.struck == STRUCK_SECOND && p.bumper == first.bumper);
    CHECK(p.at.x == first.at.x && p.at.y == first.at.y);

    /* Up to there the ball of each was in the same place at every step, give
     * or take the corner a line cuts on its way to the next point. */
    Point on_saved, on_again;
    for (long step = 0; step < p.step; step++) {
        CHECK(shotline_at(&saved, step, &on_saved) && shotline_at(&again, step, &on_again));
        CHECK_NEAR(hypot(on_saved.x - on_again.x, on_saved.y - on_again.y), 0, 1.0);
    }
    CHECK(shotline_at(&saved, p.step + 40, &on_saved) && shotline_at(&again, p.step + 40, &on_again));
    CHECK(hypot(on_saved.x - on_again.x, on_saved.y - on_again.y) > 20);

    /* Nudge that bumper a little instead: both shots strike it, apart. */
    moved = t;
    CHECK(table_place_bumper(&moved, first.bumper, t.bumpers[first.bumper].x - 1.5,
                             t.bumpers[first.bumper].y + 1));
    play_line(&moved, &again, 10);
    CHECK(shotline_parting(&saved, &again, &p));
    CHECK(p.bumper == first.bumper && p.struck != STRUCK_NEITHER);
    CHECK(p.step >= saved.steps[first.vertex] - 8 && p.step <= saved.steps[first.vertex] + 8);
    CHECK_NEAR(hypot(p.at.x - first.at.x, p.at.y - first.at.y), 0, 15);

    /* Leave that bumper where it is and give it more kick: both shots strike
     * it on the same spot, and part there because it threw them off at
     * different speeds. Either way about, that bumper is named. */
    Table kicked = t;
    CHECK(table_set_bumper_kick(&kicked, first.bumper, 900));
    play_line(&kicked, &again, 10);
    CHECK(shotline_parting(&saved, &again, &p));
    CHECK(p.struck == STRUCK_ALIKE && p.bumper == first.bumper);
    CHECK(p.at.x == first.at.x && p.at.y == first.at.y);
    CHECK(p.step == saved.steps[first.vertex]);
    CHECK(shotline_parting(&again, &saved, &p));
    CHECK(p.struck == STRUCK_ALIKE && p.bumper == first.bumper);
    CHECK(p.step == saved.steps[first.vertex]);
    /* The replay is seen to part as soon as it has struck the bumper. */
    play_line(&kicked, &part, (saved.steps[first.vertex] - 0.5) * SIM_DT);
    CHECK(part.n_hits == 1 && part.steps[part.n_points - 1] == saved.steps[first.vertex]);
    CHECK(shotline_parting(&saved, &part, &p) && p.struck == STRUCK_ALIKE);
    play_line(&kicked, &part, (saved.steps[first.vertex] - 1.5) * SIM_DT);
    CHECK(part.n_hits == 0 && part.n_points > 10);
    CHECK(!shotline_parting(&saved, &part, &p));

    /* The kick of a later bumper parts them later, at that bumper. */
    const LineHit second = saved.hits[1];
    CHECK(second.bumper != first.bumper && second.off == BUMPER_DEFAULT_KICK);
    kicked = t;
    CHECK(table_set_bumper_kick(&kicked, second.bumper, 1000));
    play_line(&kicked, &again, 10);
    CHECK(shotline_parting(&saved, &again, &p));
    CHECK(p.struck == STRUCK_ALIKE && p.bumper == second.bumper);
    CHECK(p.at.x == second.at.x && p.at.y == second.at.y);

    /* A kick too small to change how the ball came off parts nothing. */
    Table fast = empty_table();
    fast.n_bumpers = 1;
    fast.bumpers[0] = (Bumper){180, 150, 22, BUMPER_DEFAULT_KICK};
    fast.shot = (Shot){0, 2000};
    play_line(&fast, &part, 10);
    CHECK(part.n_hits >= 1 && part.hits[0].off > 1500);
    CHECK(table_set_bumper_kick(&fast, 0, 1500));
    play_line(&fast, &again, 10);
    CHECK(!shotline_parting(&part, &again, &p));
    play_line(&t, &again, 10);

    /* A bumper put in the way of a shot that struck nothing. */
    Table open = empty_table();
    open.n_bumpers = 1;
    open.bumpers[0] = (Bumper){30, 30, 22, BUMPER_DEFAULT_KICK};
    open.shot = (Shot){30, 600};
    play_line(&open, &saved, 10);
    CHECK(saved.n_hits == 0 && saved.n_points > 100);
    Point mid = saved.points[40];
    Table blocked = open;
    CHECK(table_place_bumper(&blocked, 0, mid.x, mid.y));
    play_line(&blocked, &again, 10);
    CHECK(shotline_parting(&saved, &again, &p));
    CHECK(p.struck == STRUCK_SECOND && p.bumper == 0);
    CHECK(p.step > 0 && p.step < saved.steps[40]);
    CHECK_NEAR(hypot(p.at.x - blocked.bumpers[0].x, p.at.y - blocked.bumpers[0].y),
               blocked.bumpers[0].r + blocked.ball_r, 1e-6);

    /* Parted with no bumper struck: a different aim from the same start. The
     * spot is then the last point the two lines share, here the start. */
    Table aimed = open;
    aimed.shot.angle_deg += 20;
    play_line(&aimed, &again, 10);
    CHECK(shotline_parting(&saved, &again, &p));
    CHECK(p.struck == STRUCK_NEITHER && p.bumper == -1 && p.step == 0);
    CHECK(p.at.x == open.ball_x && p.at.y == open.ball_y);
}

static void test_moving_a_bumper_changes_the_shot(void)
{
    Table t = stock();
    static Prediction before, after;
    predict_shot(&t, &before);
    /* Park every bumper in the top-left corner strip, out of the shot's way. */
    for (int i = 0; i < t.n_bumpers; i++)
        CHECK(table_place_bumper(&t, i, 25 + 50 * i, 25));
    predict_shot(&t, &after);
    CHECK(after.hits != before.hits || after.duration != before.duration);

    /* A preview that never drains stops at the time limit. */
    Table box = empty_table();
    box.n_bumpers = 1;
    box.bumpers[0] = (Bumper){180, 500, 22, BUMPER_DEFAULT_KICK};
    box.shot = (Shot){0, 0};
    predict_shot(&box, &after);
    CHECK(!after.drained);
    CHECK_NEAR(after.duration, PREDICT_SECONDS, 1e-9);
    CHECK(after.hits > 3);
    CHECK(after.line.n_hits == after.hits);
}

static void test_flipper_strikes_the_ball(void)
{
    Table t = stock();
    t.n_bumpers = 0;
    t.shot = (Shot){0, 0};
    CHECK(table_place_ball(&t, 130, 440)); /* above the left flipper */
    CHECK(t.ball_x == 130 && t.ball_y == 440);

    for (int flip = 0; flip <= 1; flip++) {
        Sim sim;
        sim_init(&sim, &t);
        sim_launch(&sim);
        double fastest_up = 0, highest = t.height;
        bool landed = false;
        while (sim.in_play && sim_time(&sim) < 4) {
            sim_step(&sim);
            if (!landed && sim.vy < 0) {
                landed = true; /* first bounce off the resting flipper */
                sim.pressed[0] = flip;
            }
            if (landed) {
                if (-sim.vy > fastest_up)
                    fastest_up = -sim.vy;
                if (sim.y < highest)
                    highest = sim.y;
            }
        }
        CHECK(landed);
        if (flip) {
            CHECK(sim.lift[0] == FLIPPER_SWING);
            CHECK(fastest_up > 600);
            CHECK(highest < 400);   /* sent back up above where it was dropped */
        } else {
            CHECK(sim.lift[0] == 0);
            CHECK(fastest_up < 300);
            CHECK(highest > 440);
            CHECK(sim.drained);
        }
    }

    /* Released flippers come back to rest. */
    Sim sim;
    sim_init(&sim, &t);
    sim.pressed[1] = true;
    run_for(&sim, 0.5);
    CHECK(sim.lift[1] == FLIPPER_SWING && sim.lift[0] == 0);
    sim.pressed[1] = false;
    run_for(&sim, 0.5);
    CHECK(sim.lift[1] == 0);
}

static double gap_to_flipper(const Table *t, int i, double lift, double x, double y)
{
    const Flipper *f = &t->flippers[i];
    double dx, dy;
    flipper_direction(f, lift, &dx, &dy);
    double along = (x - f->px) * dx + (y - f->py) * dy;
    along = along < 0 ? 0 : along > f->length ? f->length : along;
    return hypot(x - f->px - dx * along, y - f->py - dy * along) - FLIPPER_RADIUS;
}

static void test_placement_rules(void)
{
    Table t = stock();

    /* Free spots are taken exactly. */
    CHECK(table_place_bumper(&t, 2, 250, 330));
    CHECK(t.bumpers[2].x == 250 && t.bumpers[2].y == 330);
    CHECK(table_place_ball(&t, 60, 400));
    CHECK(t.ball_x == 60 && t.ball_y == 400);

    /* Walls. */
    CHECK(table_place_bumper(&t, 0, -500, 165));
    CHECK(t.bumpers[0].x == 22 && t.bumpers[0].y == 165);
    CHECK(table_place_ball(&t, 1000, 1000));
    CHECK(t.ball_x == 352 && t.ball_y == 592);

    /* A bumper dropped on another bumper, or on the ball, is nudged clear. */
    t = stock();
    CHECK(table_place_bumper(&t, 0, 205, 172));
    CHECK(hypot(t.bumpers[0].x - 208, t.bumpers[0].y - 175) >= 44);
    CHECK(hypot(t.bumpers[0].x - 205, t.bumpers[0].y - 172) < 50);
    CHECK(table_place_bumper(&t, 2, 320, 535));
    CHECK(hypot(t.bumpers[2].x - 325, t.bumpers[2].y - 540) >= 30);

    /* The ball dropped inside a bumper ends up beside it. */
    t = stock();
    CHECK(table_place_ball(&t, 118, 160));
    CHECK(hypot(t.ball_x - 116, t.ball_y - 165) >= 30);
    for (int i = 0; i < t.n_bumpers; i++)
        CHECK(hypot(t.ball_x - t.bumpers[i].x, t.ball_y - t.bumpers[i].y) >= 30);

    /* Nothing may sit where a flipper swings. */
    CHECK(table_place_ball(&t, 120, 520));
    CHECK(table_place_bumper(&t, 1, 240, 505));
    for (int s = 0; s <= 20; s++) {
        double lift = FLIPPER_SWING * s / 20;
        CHECK(gap_to_flipper(&t, 0, lift, t.ball_x, t.ball_y) >= t.ball_r - 0.5);
        CHECK(gap_to_flipper(&t, 1, lift, t.bumpers[1].x, t.bumpers[1].y) >= 22 - 0.5);
    }

    /* No room at all: the request is refused and nothing moves. */
    t = stock();
    t.bumpers[0].r = 200;
    Table before = t;
    CHECK(!table_place_bumper(&t, 0, 180, 300));
    CHECK(memcmp(&t, &before, sizeof t) == 0);
    CHECK(!table_place_bumper(&t, 7, 100, 100));
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: test_core fixtures/table.json\n");
        return 2;
    }
    fixture_path = argv[1];

    static const struct {
        const char *name;
        void (*run)(void);
    } tests[] = {
        {"loads the fixture", test_loads_fixture},
        {"loads bumper kicks", test_loads_bumper_kicks},
        {"rejects bad fixtures", test_rejects_bad_fixtures},
        {"shot direction", test_shot_direction},
        {"a dropped ball drains on time", test_drop_drains_on_time},
        {"walls keep the ball in", test_walls_keep_the_ball_in},
        {"wall bounce loses speed", test_wall_bounce_loses_speed},
        {"bumper kicks", test_bumper_kicks},
        {"each bumper has its own kick", test_each_bumper_has_its_own_kick},
        {"preview is what plays", test_preview_is_what_plays},
        {"hits are numbered in order", test_hits_are_numbered_in_order},
        {"a long rally keeps its recent hits", test_long_rally_keeps_recent_hits},
        {"a line plays back in time", test_line_plays_back_in_time},
        {"a recorded shot plays again", test_recorded_shot_plays_again},
        {"finds where two shots part", test_finds_where_shots_part},
        {"moving a bumper changes the shot", test_moving_a_bumper_changes_the_shot},
        {"flipper strikes the ball", test_flipper_strikes_the_ball},
        {"placement rules", test_placement_rules},
    };
    int failed_tests = 0;
    for (size_t i = 0; i < sizeof tests / sizeof tests[0]; i++) {
        int before = failures;
        tests[i].run();
        printf("%s %s\n", failures == before ? "ok  " : "FAIL", tests[i].name);
        failed_tests += failures != before;
    }
    if (failed_tests) {
        printf("%d test(s) failed\n", failed_tests);
        return 1;
    }
    printf("all %zu tests passed\n", sizeof tests / sizeof tests[0]);
    return 0;
}
