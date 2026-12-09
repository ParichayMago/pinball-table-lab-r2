#include "physics.h"

#include <math.h>
#include <string.h>

/* A playfield tilted about 6.5 degrees: g * sin(6.5 deg), in mm/s^2. */
#define GRAVITY 1100.0

#define WALL_RESTITUTION 0.55
#define BUMPER_RESTITUTION 0.9
#define BUMPER_KICK 700.0         /* least speed a bumper throws the ball off at */
#define FLIPPER_RESTITUTION 0.4
#define FLIPPER_UP_SPEED 24.0     /* rad/s */
#define FLIPPER_DOWN_SPEED 14.0
#define MAX_BALL_SPEED 4000.0

void sim_init(Sim *sim, const Table *table)
{
    memset(sim, 0, sizeof *sim);
    sim->table = table;
    sim_reset(sim);
}

void sim_reset(Sim *sim)
{
    sim->x = sim->table->ball_x;
    sim->y = sim->table->ball_y;
    sim->vx = sim->vy = 0;
    sim->in_play = false;
    sim->steps = 0;
    sim->hits = 0;
    for (int i = 0; i < MAX_BUMPERS; i++)
        sim->hit_step[i] = -1;
}

void sim_launch(Sim *sim)
{
    sim_launch_from(sim, sim->table->ball_x, sim->table->ball_y, &sim->table->shot);
}

void sim_launch_from(Sim *sim, double x, double y, const Shot *shot)
{
    sim_reset(sim);
    sim->x = x;
    sim->y = y;
    shot_velocity(shot, &sim->vx, &sim->vy);
    sim->in_play = true;
    sim->drained = false;
}

double sim_time(const Sim *sim)
{
    return sim->steps * SIM_DT;
}

static void move_flippers(Sim *sim)
{
    const Table *t = sim->table;
    for (int i = 0; i < t->n_flippers; i++) {
        double before = sim->lift[i];
        double lift = before;
        if (sim->pressed[i]) {
            lift += FLIPPER_UP_SPEED * SIM_DT;
            if (lift > FLIPPER_SWING)
                lift = FLIPPER_SWING;
        } else {
            lift -= FLIPPER_DOWN_SPEED * SIM_DT;
            if (lift < 0)
                lift = 0;
        }
        sim->lift[i] = lift;
        sim->omega[i] = t->flippers[i].swing_sign * (lift - before) / SIM_DT;
    }
}

/* Bounces the ball off a surface with outward normal (nx, ny) that moves at
 * (svx, svy). */
static void bounce(Sim *sim, double nx, double ny, double svx, double svy, double restitution)
{
    double vn = (sim->vx - svx) * nx + (sim->vy - svy) * ny;
    if (vn < 0) {
        sim->vx -= (1 + restitution) * vn * nx;
        sim->vy -= (1 + restitution) * vn * ny;
    }
}

static void collide_walls(Sim *sim)
{
    const Table *t = sim->table;
    double r = t->ball_r;
    if (sim->x < r) {
        sim->x = r;
        bounce(sim, 1, 0, 0, 0, WALL_RESTITUTION);
    } else if (sim->x > t->width - r) {
        sim->x = t->width - r;
        bounce(sim, -1, 0, 0, 0, WALL_RESTITUTION);
    }
    if (sim->y < r) {
        sim->y = r;
        bounce(sim, 0, 1, 0, 0, WALL_RESTITUTION);
    }
}

static void collide_bumpers(Sim *sim)
{
    const Table *t = sim->table;
    for (int i = 0; i < t->n_bumpers; i++) {
        const Bumper *b = &t->bumpers[i];
        double reach = b->r + t->ball_r;
        double dx = sim->x - b->x, dy = sim->y - b->y;
        double d2 = dx * dx + dy * dy;
        if (d2 >= reach * reach)
            continue;
        double d = sqrt(d2);
        double nx = 0, ny = -1;
        if (d > 1e-9) {
            nx = dx / d;
            ny = dy / d;
        }
        sim->x = b->x + nx * reach;
        sim->y = b->y + ny * reach;
        double vn = sim->vx * nx + sim->vy * ny;
        if (vn >= 0)
            continue;
        double out = -BUMPER_RESTITUTION * vn;
        if (out < BUMPER_KICK)
            out = BUMPER_KICK;
        sim->vx += (out - vn) * nx;
        sim->vy += (out - vn) * ny;
        sim->hits++;
        sim->hit_step[i] = sim->steps;
    }
}

static void collide_flippers(Sim *sim)
{
    const Table *t = sim->table;
    double reach = FLIPPER_RADIUS + t->ball_r;
    for (int i = 0; i < t->n_flippers; i++) {
        const Flipper *f = &t->flippers[i];
        double rx = sim->x - f->px, ry = sim->y - f->py;
        double far = f->length + reach;
        if (rx * rx + ry * ry >= far * far)
            continue;
        double ex, ey;
        flipper_direction(f, sim->lift[i], &ex, &ey);
        double along = rx * ex + ry * ey;
        if (along < 0)
            along = 0;
        else if (along > f->length)
            along = f->length;
        /* Nearest point on the flipper's centre line, relative to the pivot. */
        double cx = ex * along, cy = ey * along;
        double dx = rx - cx, dy = ry - cy;
        double d2 = dx * dx + dy * dy;
        if (d2 >= reach * reach)
            continue;
        double d = sqrt(d2);
        double nx = -ey, ny = ex;
        if (ny > 0) {
            nx = -nx;
            ny = -ny;
        }
        if (d > 1e-9) {
            nx = dx / d;
            ny = dy / d;
        }
        sim->x = f->px + cx + nx * reach;
        sim->y = f->py + cy + ny * reach;
        double w = sim->omega[i];
        bounce(sim, nx, ny, -w * cy, w * cx, FLIPPER_RESTITUTION);
    }
}

void sim_step(Sim *sim)
{
    move_flippers(sim);
    if (!sim->in_play)
        return;
    sim->steps++;

    sim->vy += GRAVITY * SIM_DT;
    sim->x += sim->vx * SIM_DT;
    sim->y += sim->vy * SIM_DT;

    collide_bumpers(sim);
    collide_flippers(sim);
    collide_walls(sim);

    double speed2 = sim->vx * sim->vx + sim->vy * sim->vy;
    if (speed2 > MAX_BALL_SPEED * MAX_BALL_SPEED) {
        double k = MAX_BALL_SPEED / sqrt(speed2);
        sim->vx *= k;
        sim->vy *= k;
    }

    if (sim->y - sim->table->ball_r > sim->table->height) {
        sim->in_play = false;
        sim->drained = true;
    }
}
