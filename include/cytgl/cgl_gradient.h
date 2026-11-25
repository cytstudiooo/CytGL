// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_gradient.h
  * @brief   LCD UI framework - integer colour ramps (linear + radial).
  *
  *  A gradient answers one question -- "which colour is at this point of a
  *  shape" -- and it is a *canvas primitive*, not a widget: like `cgl_arc` it
  *  lives in its own translation unit but only ever draws into a
  *  `cgl_canvas_t`, so pan / warp / clip / src_clip all keep working with no
  *  special cases.
  *
  *  Why a module of its own and not four more functions in cgl_canvas.c
  *  ------------------------------------------------------------------
  *  The canvas is already the largest file in the framework (2271 lines) and
  *  every line added to it is a line every reader of the rasteriser has to
  *  walk past. A gradient is a self-contained question with its own state (a
  *  stop table), exactly like `cgl_arc` -- so it follows the same rule the arc
  *  set: its own header, its own .c, canvas-level `cgl_canvas_*` names.
  *
  *  The band pipeline decides the shape of the implementation
  *  --------------------------------------------------------
  *  A band is CGL_CFG_BAND_H rows tall and the whole widget tree is repainted
  *  for each one, so the cost that matters is **per row** and **per pixel**,
  *  in that order:
  *
  *    - a **vertical** ramp is one colour per row. That is one interpolation
  *      plus one `cgl_canvas_hline()` per row, and because hline goes through
  *      the ordinary coordinate path it is warp-correct for free -- the ramp
  *      is computed in *source* coordinates (the gradient belongs to the
  *      widget, not to the destination) and the deformer moves the result.
  *    - a **horizontal** ramp varies per pixel. Without a warp it takes the
  *      row-pointer path (`cgl_canvas_row()` + an explicit clip clamp) and
  *      with a warp installed it falls back to `cgl_canvas_pixel()` per pixel,
  *      which is the only public door that maps a single point. Both paths
  *      produce the same pixels; the warp one is simply more expensive, and
  *      page transitions are the only time it runs.
  *
  *  No floating point, no heap
  *  --------------------------
  *  Positions are Q8 (0 = the near edge, 256 = the far edge) and the ramp is
  *  `cgl_color_lerp_q8()` between two stops. The stop table is an array inside
  *  the descriptor (`CGL_CFG_GRADIENT_STOPS` entries), so a ramp can be a
  *  `static const` in flash and the widget only stores a pointer to it.
  *
  *  Cost note for the multi-stop case: with two stops at 0 and 256 (what
  *  `cgl_gradient_set2()` produces) the local fraction is the position itself
  *  and there is **no division at all**. Any other table costs one division per
  *  interpolated point, which on a horizontal ramp means per pixel.
  *
  *  Banding
  *  -------
  *  A ramp across a dim range spans only a handful of the 32/64/32 levels an
  *  RGB565 channel has, and truncating to the nearest one turns it into a stack
  *  of flat bands rather than a gradient (the demo sky: 18 distinct colours over
  *  150 rows, one of them 18 rows tall). So the fills are **ordered-dithered**:
  *  each channel is truncated *plus* a threshold from a 4x4 Bayer matrix indexed
  *  by the screen pixel, and a value between two levels comes out as a mix of
  *  the two.
  *
  *  Two consequences worth knowing before drawing on top of one:
  *
  *    - a pixel of a dithered fill is **not** exactly `cgl_gradient_at()` at
  *      that position; it is that value plus at most one level, and the 4x4
  *      neighbourhood averages back to it. Assert on the neighbourhood, or
  *      compare with a 1-level tolerance -- do not compare pixel for pixel.
  *    - a value already on a level is untouched, so flat fills, the ends of a
  *      ramp and every single-colour shape are bit-identical either way.
  *
  *  `CGL_CFG_GRADIENT_DITHER = 0` disables it (0 RAM either way; the matrix is
  *  16 B of `static const`).
  ******************************************************************************
  */
#ifndef CGL_GRADIENT_H
#define CGL_GRADIENT_H

#include <cytgl/cgl_types.h>
#include <cytgl/cgl_canvas.h>
#include <cytgl/cytgl_config.h>

/* --------------------------------------------------------------------------
 * Direction
 * ------------------------------------------------------------------------ */

typedef enum
{
    CGL_GRAD_H = 0, /**< left -> right: `a` at x0, `b` at x1  */
    CGL_GRAD_V = 1  /**< top  -> bottom: `a` at y0, `b` at y1 */
} cgl_grad_dir_t;

/* --------------------------------------------------------------------------
 * Descriptor
 *
 * `count` is the number of valid entries in `stop[]`. 0 entries draws
 * CGL_COLOR_BLACK, 1 entry draws that one colour flat, >= 2 is a ramp. The
 * positions must be given **non-decreasing**; `cgl_gradient_add_stop()`
 * enforces that and rejects (and counts) anything that would go backwards.
 *
 * The descriptor is owned by the caller and is only **read** by the drawing
 * functions, so the usual place for one is a `static const` next to the page
 * that uses it. A widget that owns one stores a pointer; nothing copies it.
 * ------------------------------------------------------------------------ */
typedef struct
{
    uint16_t pos_q8;    /**< 0 = the near edge, 256 = the far edge            */
    cgl_color_t color;  /**< colour at `pos_q8`                               */
} cgl_grad_stop_t;

typedef struct
{
    uint8_t dir;    /**< cgl_grad_dir_t                                       */
    uint8_t count;  /**< valid entries in stop[]                              */
    cgl_grad_stop_t stop[CGL_CFG_GRADIENT_STOPS];
} cgl_gradient_t;

/* --------------------------------------------------------------------------
 * Building a descriptor
 * ------------------------------------------------------------------------ */

/** Empty ramp (no stops, direction `dir`). */
void cgl_gradient_init(cgl_gradient_t *g, cgl_grad_dir_t dir);

/**
 * The common case in one call: two stops, `a` at 0 and `b` at 256.
 *
 * It is worth having separately from `add_stop()` because of what it makes
 * free: with the span being exactly 256 the per-point local fraction **is**
 * the position, so the interpolator takes a shift-free path and a full-screen
 * horizontal ramp costs no division at all (see the note at the top).
 */
void cgl_gradient_set2(cgl_gradient_t *g, cgl_color_t a, cgl_color_t b);

/**
 * Append a stop. Rejected (returns false, counts in
 * `cgl_gradient_stops_dropped()`) when the table is full or when `pos_q8` is
 * lower than the position of the stop already there -- a table that goes
 * backwards has no meaning and would silently turn into one that does.
 */
bool cgl_gradient_add_stop(cgl_gradient_t *g, uint16_t pos_q8, cgl_color_t color);

/** Drop every stop (back to the state `cgl_gradient_init()` leaves). */
void cgl_gradient_clear(cgl_gradient_t *g);

/**
 * The colour at `t_q8` (0..256). Below the first stop it is the first stop's
 * colour and above the last one it is the last stop's -- a ramp is sampled,
 * not extrapolated, so a caller cannot walk off the end of it.
 *
 * This is the door for anything that draws pixel by pixel itself (a custom
 * widget, a label that wants a gradient foreground): the ramp arithmetic is
 * here and not re-derived per caller.
 */
cgl_color_t cgl_gradient_at(const cgl_gradient_t *g, uint16_t t_q8);

/* --------------------------------------------------------------------------
 * Rasterisers
 *
 * All four **overwrite** (they are fills, not blends) and all four clear every
 * pixel of the shape they cover, which is the same contract `cgl_canvas_fill_rect()`
 * has: the framework never clears a background for a widget.
 *
 * Pan / warp / clip / src_clip are honoured by every one of them, in both the
 * row-pointer and the per-pixel path.
 * ------------------------------------------------------------------------ */

/**
 * Fill `r` with a two-colour linear ramp. This is the one a button, a panel or
 * a progress bar wants; for more than two colours build a descriptor and use
 * `cgl_canvas_fill_rect_gradient_stops()`.
 */
void cgl_canvas_fill_rect_gradient(cgl_canvas_t *c, cgl_rect_t r,
                                   cgl_color_t a, cgl_color_t b,
                                   cgl_grad_dir_t dir);

/** Fill `r` with the multi-stop ramp `g` (NULL or < 2 stops = CGL_COLOR_BLACK). */
void cgl_canvas_fill_rect_gradient_stops(cgl_canvas_t *c, cgl_rect_t r,
                                         const cgl_gradient_t *g);

/**
 * Fill a disc with a radial ramp: `inner` at the centre, `outer` at the rim.
 *
 * The parameter is the **distance from the centre over the radius** (Q8), so
 * it is a circle in the widget's own coordinates and it is deformed by an
 * active warp like any other shape -- it is not a screen-space effect.
 *
 * `radius <= 0` draws a single pixel in `inner`: the degenerate disc is a
 * point, not an error (same rule as `cgl_canvas_disc()`).
 */
void cgl_canvas_disc_gradient(cgl_canvas_t *c, int16_t cx, int16_t cy,
                              int16_t radius, cgl_color_t inner, cgl_color_t outer);

/** Radial ramp from the multi-stop descriptor `g` (0 = centre, 256 = rim). */
void cgl_canvas_disc_gradient_stops(cgl_canvas_t *c, int16_t cx, int16_t cy,
                                    int16_t radius, const cgl_gradient_t *g);

/* --------------------------------------------------------------------------
 * Observation
 * ------------------------------------------------------------------------ */

/**
 * How many `cgl_gradient_add_stop()` calls were rejected (table full, or a
 * position that would move backwards).
 *
 * Same pattern as `cgl_widget_children_dropped()` / `cgl_bar_range_rejected()`:
 * observable, so "my third colour is missing" does not have to be guessed by
 * looking at the ramp. Under a normal configuration it is 0.
 */
uint32_t cgl_gradient_stops_dropped(void);

#endif /* CGL_GRADIENT_H */
