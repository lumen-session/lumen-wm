/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   backend-wlr-cloth.c for the Lumen window manager

   This program is free software; you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation; either version 2 of the License, or
   (at your option) any later version.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   See the COPYING file for a copy of the GNU General Public License.
*/


/* The silk and the dust of lumen-compositor (Lumen's picom), without the
   drawing: how a window dragged about bends, and where the specks of one
   that closes fly. Kept as they are there, so both desktops move alike. */

#include "backend-wlr-cloth.h"

#include <math.h>
#include <string.h>

#define min2(a, b) ((a) < (b) ? (a) : (b))
#define max2(a, b) ((a) > (b) ? (a) : (b))

/// "curtain": the window is simulated as silk, after github.com/Ashutos1997/Cloth-Sim:
/// a grid of particles moved by Verlet integration and held together by distance
/// constraints, structural (to the neighbours), shear (diagonals) and bend (two
/// apart), relaxed a few times per step. Silk is light and loose: few relaxations,
/// weak shear and bend, little drag, and the air makes it flutter.
#define CLOTH_STEP (1.0 / 240.0)
/// The cloth moves at this fraction of real time: slow, dreamy silk.
#define CLOTH_TIME_SCALE 0.5
#define CLOTH_ITERATIONS 4
#define CLOTH_SHEAR 0.08
#define CLOTH_BEND 0.12
/// While the window moves: velocity lost to the air, per second, and the spring
/// pulling the cloth back to the flat window (s^-2), weak so the cloth flows.
#define CLOTH_DRAG 2.2
#define CLOTH_RESTORE 26.0
/// Once the window is let go (still for CLOTH_LET_GO seconds), both change, over
/// CLOTH_SETTLE seconds, to critical damping: the cloth glides back flat in about a
/// second, without swinging past.
#define CLOTH_DRAG_LET_GO 11.0
#define CLOTH_RESTORE_LET_GO 30.0
#define CLOTH_LET_GO 0.08
#define CLOTH_SETTLE 0.15
/// Once let go, what is drawn glides from the bent cloth to the flat window over
/// this many seconds, whatever the cloth does meanwhile: even one folded over
/// itself, which its springs alone may never undo. If the window moves again, the
/// bending comes back over CLOTH_FADE_IN seconds.
#define CLOTH_FADE 1.0
#define CLOTH_FADE_IN 0.25
/// A curtain hangs: each row stays at least this fraction of a row's height below
/// the one above, so it never flips up over its rod.
#define CLOTH_HANG 0.3
/// How much the air the window moves through makes it flutter, towards and away
/// from the viewer.
#define CLOTH_FLUTTER 1.6
/// How long the window's speed is averaged over, in seconds, so the cloth answers
/// the drag as a whole, not each jerk of the mouse.
#define CLOTH_SPEED_SMOOTHING 0.5
/// Distance of the viewer, in pixels, for perspective.
#define CLOTH_EYE 1400.0
/// Passes of smoothing over what is drawn, each mixing every point with its
/// neighbours, for round folds.
#define CLOTH_SMOOTH_PASSES 2


/// Where a cloth node sits on the flat window whose top left corner is (ox, oy).
static inline void cloth_rest(int i, double ox, double oy, ivec2 size, double *x, double *y) {
    *x = ox + (i % CLOTH_COLS) * (double)size.width / (CLOTH_COLS - 1);
    *y = oy + (i / CLOTH_COLS) * (double)size.height / (CLOTH_ROWS - 1);
}

static void cloth_reset(struct lw_cloth *wb, ivec2 pos, ivec2 size) {
    for (int i = 0; i < CLOTH_NODES; i++) {
        cloth_rest(i, pos.x, pos.y, size, &wb->x[i], &wb->y[i]);
        wb->z[i] = 0;
        wb->px[i] = wb->x[i];
        wb->py[i] = wb->y[i];
        wb->pz[i] = 0;
    }
}

/// Pull two cloth nodes towards `rest` apart, by `stiffness` of the way.
static inline void cloth_constrain(struct lw_cloth *wb, int a, int b, double rest,
                                   double stiffness) {
    double dx = wb->x[b] - wb->x[a], dy = wb->y[b] - wb->y[a], dz = wb->z[b] - wb->z[a];
    double dist = sqrt(dx * dx + dy * dy + dz * dz);
    if (dist < 1e-6) {
        return;
    }
    double diff = (dist - rest) / dist * stiffness;
    bool pa = a < CLOTH_COLS, pb = b < CLOTH_COLS;        // top row: pinned
    double fa = pa ? 0 : pb ? 1 : 0.5, fb = pb ? 0 : pa ? 1 : 0.5;
    wb->x[a] += dx * diff * fa;
    wb->y[a] += dy * diff * fa;
    wb->z[a] += dz * diff * fa;
    wb->x[b] -= dx * diff * fb;
    wb->y[b] -= dy * diff * fb;
    wb->z[b] -= dz * diff * fb;
}

/// Move the cloth on by one step, the window's top left corner now at (ox, oy).
static void cloth_step(struct lw_cloth *wb, double ox, double oy, ivec2 size,
                       double restore, double drag, double flutter) {
    const double h = CLOTH_STEP;
    const double keep = exp(-drag * h);
    double sw = (double)size.width / (CLOTH_COLS - 1);
    double sh = (double)size.height / (CLOTH_ROWS - 1);
    double t = wb->time;
    for (int i = 0; i < CLOTH_NODES; i++) {
        double rx, ry;
        cloth_rest(i, ox, oy, size, &rx, &ry);
        if (i < CLOTH_COLS) {
            // The top edge is the curtain rod: it goes with the window
            wb->x[i] = wb->px[i] = rx;
            wb->y[i] = wb->py[i] = ry;
            wb->z[i] = wb->pz[i] = 0;
            continue;
        }
        int c = i % CLOTH_COLS, r = i / CLOTH_COLS;
        double vx = (wb->x[i] - wb->px[i]) * keep;
        double vy = (wb->y[i] - wb->py[i]) * keep;
        double vz = (wb->z[i] - wb->pz[i]) * keep;
        wb->px[i] = wb->x[i];
        wb->py[i] = wb->y[i];
        wb->pz[i] = wb->z[i];
        // Turbulent air, more the lower down and the faster the window moves
        double depth = (double)r / (CLOTH_ROWS - 1);
        double gust = 0.6 * sin(0.9 * c + 1.1 * r - 2.2 * t) +
                      0.4 * sin(-0.7 * c + 1.5 * r + 1.4 * t);
        double az = flutter * depth * gust - restore * wb->z[i];
        double ax = restore * (rx - wb->x[i]) + 0.25 * flutter * depth * gust;
        double ay = restore * (ry - wb->y[i]);
        wb->x[i] += vx + ax * h * h;
        wb->y[i] += vy + ay * h * h;
        wb->z[i] += vz + az * h * h;
    }
    for (int k = 0; k < CLOTH_ITERATIONS; k++) {
        for (int r = 0; r < CLOTH_ROWS; r++) {
            for (int c = 0; c < CLOTH_COLS; c++) {
                int i = r * CLOTH_COLS + c;
                if (c + 1 < CLOTH_COLS) {
                    cloth_constrain(wb, i, i + 1, sw, 1.0);
                }
                if (r + 1 < CLOTH_ROWS) {
                    cloth_constrain(wb, i, i + CLOTH_COLS, sh, 1.0);
                }
                if (c + 1 < CLOTH_COLS && r + 1 < CLOTH_ROWS) {
                    double d = hypot(sw, sh);
                    cloth_constrain(wb, i, i + CLOTH_COLS + 1, d, CLOTH_SHEAR);
                    cloth_constrain(wb, i + 1, i + CLOTH_COLS, d, CLOTH_SHEAR);
                }
                if (c + 2 < CLOTH_COLS) {
                    cloth_constrain(wb, i, i + 2, 2 * sw, CLOTH_BEND);
                }
                if (r + 2 < CLOTH_ROWS) {
                    cloth_constrain(wb, i, i + 2 * CLOTH_COLS, 2 * sh,
                                    CLOTH_BEND);
                }
            }
        }
    }
    for (int i = CLOTH_COLS; i < CLOTH_NODES; i++) {
        double lowest = wb->y[i - CLOTH_COLS] + CLOTH_HANG * sh;
        if (wb->y[i] < lowest) {
            wb->y[i] = lowest;
        }
    }
    wb->time += h;
}

/// What to draw for the cloth: how far each node moves on screen, with perspective,
/// and how it is lit: from the top left, with silk's sheen. `show` is how much of the
/// bending to draw: 0 is flat, 1 the cloth as simulated, more exaggerates it.
static void cloth_shape(struct lw_cloth *wb, ivec2 pos, ivec2 size, double show) {
    static const double L[3] = {-0.37, -0.55, 0.75};        // light, normalised below
    double ll = sqrt(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
    double lx = L[0] / ll, ly = L[1] / ll, lz = L[2] / ll;
    double hx = lx, hy = ly, hz = lz + 1;        // half way to the viewer
    double hl = sqrt(hx * hx + hy * hy + hz * hz);
    hx /= hl, hy /= hl, hz /= hl;
    double flat_sheen = pow(hz, 40);
    double cx = pos.x + size.width / 2.0, cy = pos.y + size.height / 2.0;

    wb->cols = CLOTH_COLS;
    wb->rows = CLOTH_ROWS;
    for (int i = 0; i < CLOTH_NODES; i++) {
        int c = i % CLOTH_COLS, r = i / CLOTH_COLS;
        double rx, ry;
        cloth_rest(i, pos.x, pos.y, size, &rx, &ry);
        double s = CLOTH_EYE / (CLOTH_EYE - min2(wb->z[i], CLOTH_EYE / 5));
        wb->shape[i] = (vec2){
            .x = (cx + (wb->x[i] - cx) * s - rx) * show,
            .y = (cy + (wb->y[i] - cy) * s - ry) * show,
        };

        int l = c > 0 ? i - 1 : i, rt = c + 1 < CLOTH_COLS ? i + 1 : i;
        int up = r > 0 ? i - CLOTH_COLS : i;
        int dn = r + 1 < CLOTH_ROWS ? i + CLOTH_COLS : i;
        double ux = wb->x[rt] - wb->x[l], uy = wb->y[rt] - wb->y[l],
               uz = wb->z[rt] - wb->z[l];
        double vx = wb->x[dn] - wb->x[up], vy = wb->y[dn] - wb->y[up],
               vz = wb->z[dn] - wb->z[up];
        double nx = uy * vz - uz * vy, ny = uz * vx - ux * vz, nz = ux * vy - uy * vx;
        double nl = sqrt(nx * nx + ny * ny + nz * nz);
        double light = 1;
        if (nl > 1e-6) {
            nx /= nl, ny /= nl, nz /= nl;
            if (nz < 0) {
                nx = -nx, ny = -ny, nz = -nz;
            }
            double diffuse = nx * lx + ny * ly + nz * lz;
            double sheen = pow(max2(nx * hx + ny * hy + nz * hz, 0.0), 16);
            // Flat is lit as is; folds turn towards or away from the light
            light = 1 + 1.1 * (diffuse - lz) + 0.3 * (sheen - flat_sheen);
        }
        light = light < 0.65 ? 0.65 : light > 1.25 ? 1.25 : light;
        wb->shade[i] = (float)(1 + (light - 1) * min2(show, 1.0));
    }
    if (show > 1) {
        // Exaggerated, the rows still hang one below the other
        double sh = (double)size.height / (CLOTH_ROWS - 1);
        for (int i = CLOTH_COLS; i < CLOTH_NODES; i++) {
            double highest = wb->shape[i - CLOTH_COLS].y - (1 - CLOTH_HANG) * sh;
            wb->shape[i].y = max2(wb->shape[i].y, highest);
        }
    }
    for (int pass = 0; pass < CLOTH_SMOOTH_PASSES; pass++) {
        vec2 shape[CLOTH_NODES];
        float shade[CLOTH_NODES];
        memcpy(shape, wb->shape, sizeof(shape));
        memcpy(shade, wb->shade, sizeof(shade));
        // The top row stays on its rod
        for (int i = CLOTH_COLS; i < CLOTH_NODES; i++) {
            int c = i % CLOTH_COLS, r = i / CLOTH_COLS;
            double sx = 4 * shape[i].x, sy = 4 * shape[i].y, sl = 4 * shade[i];
            double total = 4;
            const int dc[4] = {-1, 1, 0, 0}, dr[4] = {0, 0, -1, 1};
            for (int k = 0; k < 4; k++) {
                int nc = c + dc[k], nr = r + dr[k];
                if (nc < 0 || nc >= CLOTH_COLS || nr < 0 || nr >= CLOTH_ROWS) {
                    continue;
                }
                int j = nr * CLOTH_COLS + nc;
                sx += shape[j].x;
                sy += shape[j].y;
                sl += shade[j];
                total += 1;
            }
            wb->shape[i] = (vec2){.x = sx / total, .y = sy / total};
            wb->shade[i] = (float)(sl / total);
        }
    }
}

/// Move the "curtain" cloth on by `dt`; the window's top left corner went from
/// `wb->last_pos` to `pos`. Returns whether it has settled.
bool lw_cloth_update(struct lw_cloth *wb, ivec2 pos, ivec2 size,
                           double dt) {
    ivec2 from = wb->last_pos;
    double moved = hypot(pos.x - from.x, pos.y - from.y);
    if (!wb->active) {
        cloth_reset(wb, from, size);
        wb->fade = 1;
        wb->backlog = 0;
    }
    double frame = dt > 0 ? dt : CLOTH_STEP;
    double follow = 1 - exp(-frame / CLOTH_SPEED_SMOOTHING);
    wb->speed += (moved / frame - wb->speed) * follow;
    wb->still = moved > 0 ? 0 : wb->still + dt;
    double let_go = (wb->still - CLOTH_LET_GO) / CLOTH_SETTLE;
    let_go = let_go < 0 ? 0 : let_go > 1 ? 1 : let_go;
    double restore = CLOTH_RESTORE + let_go * (CLOTH_RESTORE_LET_GO - CLOTH_RESTORE);
    double drag = CLOTH_DRAG + let_go * (CLOTH_DRAG_LET_GO - CLOTH_DRAG);
    double flutter = CLOTH_FLUTTER * wb->speed;

    // At least one step, so the rod is where the window is; what that takes
    // beyond its share comes off the next frames.
    wb->backlog += frame * CLOTH_TIME_SCALE;
    int steps = (int)floor(wb->backlog / CLOTH_STEP);
    steps = steps < 1 ? 1 : steps > 24 ? 24 : steps;
    wb->backlog -= steps * CLOTH_STEP;
    wb->backlog = wb->backlog < -CLOTH_STEP ? -CLOTH_STEP : wb->backlog;
    for (int s = 1; s <= steps; s++) {
        // The rod moves smoothly along the way the window went this frame
        double f = (double)s / steps;
        cloth_step(wb, from.x + (pos.x - from.x) * f, from.y + (pos.y - from.y) * f,
                   size, restore, drag, flutter);
    }
    if (wb->still > CLOTH_LET_GO) {
        wb->fade -= dt / CLOTH_FADE;
    } else {
        wb->fade = min2(wb->fade + dt / CLOTH_FADE_IN, 1.0);
    }
    if (wb->fade <= 0) {
        return true;        // flat: stop, the cloth starts afresh next time
    }
    double f = wb->fade;
    // The strength scales what is drawn, not the forces: the constraints hold the
    // cloth to much the same shape whatever pulls at it.
    cloth_shape(wb, pos, size, f * f * (3 - 2 * f) * wb->strength);
    return false;
}

/// Catmull-Rom weights for a point `t` (0 to 1) of the way between the 2nd and 3rd
/// of 4 nodes.
static inline void catmull_rom_weights(double t, double w[4]) {
    double t2 = t * t, t3 = t2 * t;
    w[0] = 0.5 * (-t3 + 2 * t2 - t);
    w[1] = 0.5 * (3 * t3 - 5 * t2 + 2);
    w[2] = 0.5 * (-3 * t3 + 4 * t2 + t);
    w[3] = 0.5 * (t3 - t2);
}

/// How far the cloth bends the point `u`, `t` (0 to 1 across and down the window), and
/// how lit it is there.
void lw_cloth_at(const struct lw_cloth *wb, double u, double t, double *x, double *y,
                 double *light) {
    const int cols = CLOTH_COLS, rows = CLOTH_ROWS;
    double wx[4], wy[4], gx, gy;
    int cx, cy, r, c;

    u = u < 0 ? 0 : u > 1 ? 1 : u;
    t = t < 0 ? 0 : t > 1 ? 1 : t;
    gx = u * (cols - 1), gy = t * (rows - 1);
    cx = min2((int)gx, cols - 2), cy = min2((int)gy, rows - 2);
    catmull_rom_weights(gx - cx, wx);
    catmull_rom_weights(gy - cy, wy);
    *x = *y = *light = 0;
    for (r = 0; r < 4; r++) {
        int row = max2(0, min2(cy - 1 + r, rows - 1));

        for (c = 0; c < 4; c++) {
            int i = row * cols + max2(0, min2(cx - 1 + c, cols - 1));
            double weight = wy[r] * wx[c];

            *x += weight * wb->shape[i].x;
            *y += weight * wb->shape[i].y;
            *light += weight * wb->shade[i];
        }
    }
}

/// The furthest any point is moved: Catmull-Rom weights add up to at most 1.25 in
/// absolute value along each axis.
double lw_cloth_reach(const struct lw_cloth *wb) {
    double most = 0;
    int i;

    for (i = 0; i < CLOTH_NODES; i++) {
        most = max2(most, fabs(wb->shape[i].x));
        most = max2(most, fabs(wb->shape[i].y));
    }
    return most * 1.5625;
}

/// A window turning to dust (Lumen). It is cut into specks of DUST_SPECKS or so; a
/// sweep across it, left to right and a little downwards, lets them go over the
/// first half of the effect, and each drifts up and away with the wind for a third
/// to a half of it, shrinking and fading.
#define DUST_SPECKS 25000.0


static inline uint32_t dust_hash(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

/// The `k`th random number, 0 to 1, of the speck at `gx`, `gy`.
static inline double dust_random(const struct lw_dust *dust, int gx, int gy, uint32_t k) {
    uint32_t h = dust_hash((uint32_t)gx * 73856093U ^ (uint32_t)gy * 19349663U ^
                           dust->seed ^ (k + 1) * 83492791U);
    return (double)h / 4294967296.0;
}

static inline int dust_cell(const struct lw_dust *dust) {
    double area = (double)max2(dust->size.width, 1) * max2(dust->size.height, 1);
    return max2(4, (int)ceil(sqrt(area / DUST_SPECKS)));
}

/// How far the speck at `gx`, `gy` has gone: 0 or less while it is still in place,
/// 1 or more once it has faded away.
static double dust_fraction(const struct lw_dust *dust, int gx, int gy, int cell) {
    double u = ((gx + 0.5) * cell) / max2(dust->size.width, 1);
    double v = ((gy + 0.5) * cell) / max2(dust->size.height, 1);
    double key = 0.8 * u + 0.2 * v + (dust_random(dust, gx, gy, 0) - 0.5) * 0.15;
    key = key < 0 ? 0 : key > 1 ? 1 : key;
    double start = 0.5 * key;
    double life = 0.32 + 0.18 * dust_random(dust, gx, gy, 1);
    return (dust->progress - start) / life;
}

/// Where the wind has taken the speck at `gx`, `gy`, how much of its size is left and
/// how much of it is seen. Returns false once it is gone.
bool lw_dust_speck(const struct lw_dust *dust, int gx, int gy, double *dx, double *dy,
                   double *s, double *a) {
    int cell = dust_cell(dust);
    double w = max2(dust->size.width, 1), h = max2(dust->size.height, 1);
    double f = dust_fraction(dust, gx, gy, cell);
    double r[4], u, v, e;
    uint32_t k;

    *dx = *dy = 0;
    *s = *a = 1;
    if (f >= 1) return false;
    if (f <= 0) return true;
    for (k = 0; k < 4; k++)
        r[k] = dust_random(dust, gx, gy, k + 2);
    u = ((gx + 0.5) * cell) / w, v = ((gy + 0.5) * cell) / h;
    e = pow(f, 1.6);            // the wind takes it slowly, then faster
    *dx = (140 + 380 * r[0]) * e + (u - 0.5) * 120 * e +
        18 * sin(2 * M_PI * (r[2] + 1.3 * f)) * f;
    *dy = -(70 + 260 * r[1]) * e + (v - 0.5) * 70 * e +
        14 * cos(2 * M_PI * (r[3] + 1.1 * f)) * f;
    *s = 1 - 0.7 * f;
    *a = 1 - f * f;             // seen most of the way, gone at the end
    return true;
}

int lw_dust_cell(const struct lw_dust *dust) {
    return dust_cell(dust);
}

/// How far a speck of dust can be from where it started, at `progress`, on each side:
/// bounds of the displacement in `lw_dust_speck`, for
/// any speck still drawn. A speck starts at 0.5 * its key (0 or more) and lives at
/// least 0.32, so none has gone further than progress / 0.32; one gone all the way
/// (1) is no longer drawn. Keep the two in step.
void lw_dust_reach(double progress, double *left, double *right, double *up,
                       double *down) {
    double f = progress <= 0 ? 0 : progress / 0.32;
    f = f > 1 ? 1 : f;
    double e = pow(f, 1.6);
    *right = (140 + 380) * e + 0.5 * 120 * e + 18 * f;
    *left = 0.5 * 120 * e + 18 * f;
    *up = (70 + 260) * e + 0.5 * 70 * e + 14 * f;
    *down = 0.5 * 70 * e + 14 * f;
}
