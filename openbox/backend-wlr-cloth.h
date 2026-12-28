/* -*- indent-tabs-mode: nil; tab-width: 4; c-basic-offset: 4; -*-

   backend-wlr-cloth.h for the Lumen window manager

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


#ifndef __backend_wlr_cloth_h
#define __backend_wlr_cloth_h

#include <stdbool.h>
#include <stdint.h>

#define CLOTH_COLS 14
#define CLOTH_ROWS 10
#define CLOTH_NODES (CLOTH_COLS * CLOTH_ROWS)

typedef union {
    struct { int x, y; };
    struct { int width, height; };
} ivec2;

typedef struct { double x, y; } vec2;

/*! A window as cloth, hanging from its top edge. Zeroed, it is flat. */
struct lw_cloth {
    bool active;                /* it bends */
    ivec2 last_pos;             /* where the window was in the last update */
    double strength;            /* how much of the bending is shown */

    /* particles: now and a step ago, on screen, z towards the viewer */
    double x[CLOTH_NODES], y[CLOTH_NODES], z[CLOTH_NODES];
    double px[CLOTH_NODES], py[CLOTH_NODES], pz[CLOTH_NODES];
    double time;                /* moving for so long, for the turbulence */
    double speed;               /* the window's, smoothed, pixels a second */
    double still;               /* seconds without moving */
    double backlog;             /* cloth time not stepped through yet */
    double fade;                /* down to 0 once let go */

    /* what to draw: how far each node moves, and how lit it is */
    vec2 shape[CLOTH_NODES];
    float shade[CLOTH_NODES];
    int cols, rows;
};

/*! Moves it on by dt seconds, the window now at pos; true once it is flat. */
bool lw_cloth_update(struct lw_cloth *wb, ivec2 pos, ivec2 size, double dt);
void lw_cloth_at(const struct lw_cloth *wb, double u, double t, double *x,
                 double *y, double *light);
double lw_cloth_reach(const struct lw_cloth *wb);

/*! A window turning to dust: cut into specks on a grid of lw_dust_cell(). */
struct lw_dust {
    double progress;            /* 0 to 1 */
    ivec2 size;                 /* the window's */
    uint32_t seed;
};

int lw_dust_cell(const struct lw_dust *dust);
bool lw_dust_speck(const struct lw_dust *dust, int gx, int gy, double *dx,
                   double *dy, double *s, double *a);
/*! How far a speck may be from where it was, on each side. */
void lw_dust_reach(double progress, double *left, double *right, double *up,
                   double *down);

#endif
