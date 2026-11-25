// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_blur.h
  * @brief   LCD UI framework - soft edges, shadows and in-band blur.
  *
  *  Why "blur the geometry", not "blur the pixels"
  *  ---------------------------------------------
  *  The usual software blur reads the pixels around a target and averages them.
  *  This renderer cannot do that for a large region, and the reason is worth
  *  stating once, here, because it decides the shape of every API below:
  *
  *    - there is **no framebuffer** (320x172x2 = 110 KB does not fit in the
  *      32 KB of RAM this framework targets). What exists is one band of
  *      CGL_CFG_BAND_H rows, rasterised from the widget tree and pushed out;
  *    - a band is **CGL_CFG_BAND_H (4) rows tall**. A vertical blur of radius r
  *      needs rows up to r above and below the row being written, and those rows
  *      are simply not in the buffer. Each band redraws the tree from the root,
  *      so the *content* is reproducible, but a primitive cannot ask the tree to
  *      re-render a neighbouring row: the walker is already inside a draw call;
  *    - therefore a **vertical** pixel blur is only exact when the region fits
  *      inside one band. Anything taller gets its vertical window clamped at each
  *      band boundary, which shows up as a seam every CGL_CFG_BAND_H rows.
  *
  *  So this module has two families, and they are different tools:
  *
  *  **Soft shapes (the ones to reach for).** A blurred edge is, exactly, a
  *  coverage ramp instead of a coverage step -- so instead of blurring pixels,
  *  the coverage is computed in closed form from the geometry (a smoothstep
  *  ramp of width `feather`, separable for a rectangle, radial for a disc).
  *  That makes the result a function of the shape alone: **band-independent, no
  *  seam, no scratch, no extra RAM**, and O(1) per pixel instead of O(radius).
  *  `cgl_canvas_fill_rect_soft()`, `cgl_canvas_shadow_rect()` and
  *  `cgl_canvas_disc_soft()` are this family, and `cgl_shadow` (the widget at
  *  the bottom of this file) is what a page actually uses.
  *
  *  This is the same trade the framework already made for the page transition:
  *  `cgl_canvas.h` deforms the *geometry* rather than resampling the image,
  *  for the same reason (a full-screen buffer does not exist). A soft edge
  *  belongs to that family, not to the image-processing one.
  *
  *  **In-band box blur (`cgl_canvas_box_blur`) -- read its notes before use.**
  *  This one really does average pixels, which is the only way to do "frosted
  *  glass" (blur *whatever is behind*, which is by definition not known from the
  *  geometry). It is exact horizontally and band-limited vertically.
  *
  *  Both are integer-only, allocate nothing, and honour pan / clip / warp.
  ******************************************************************************
  */
#ifndef CGL_BLUR_H
#define CGL_BLUR_H

#include <cytgl/cgl_types.h>
#include <cytgl/cgl_canvas.h>
#include <cytgl/cgl_widget.h>
#include <cytgl/cytgl_config.h>

/* --------------------------------------------------------------------------
 * Soft shapes
 * ------------------------------------------------------------------------ */

/**
 * Filled rectangle with a **feathered edge**: `feather` pixels of smoothstep
 * ramp instead of a one-pixel step. `feather == 0` is the ordinary hard-edged
 * rectangle.
 *
 * The two properties that make it worth having as a primitive rather than as
 * "draw a few nested rectangles":
 *
 *   - **The ink budget is exact.** Along a row, the coverage of the left ramp
 *     plus the flat middle plus the right ramp sums to exactly the rectangle's
 *     width (and likewise down a column), because the ramp is a smoothstep and
 *     smoothstep satisfies `s(t) + s(256-t) == 256`. So a soft rectangle covers
 *     exactly as much area as a hard one of the same size: a shadow that "looks
 *     about right" but weighs 8 % more is a different grey, and nothing in a
 *     screenshot would say so. (The property holds while the rectangle is at
 *     least `2 x feather` wide; narrower than that, the two ramps overlap and
 *     the shape loses ink, which is what makes a tiny caster a faint smudge.)
 *   - **It is separable and analytic.** One multiply per pixel, no radius-sized
 *     loop, and the result does not depend on which band is being drawn.
 *
 * The feather is centred on the shape's edge, so growing `feather` spreads the
 * same ink over more pixels rather than moving the edge.
 *
 * @param alpha_q8  0..256; 256 means "as opaque as `color`". `CGL_CANVAS_INK_OPAQUE`
 *                  (cgl_canvas_set_ink_alpha) is folded in on top, like every
 *                  other blended primitive.
 *
 * Cost is proportional to `(width + 2*feather) x (height + 2*feather)`, of which
 * the interior takes ~3 comparisons per pixel and only the ~2*feather boundary
 * pixels per row pay for a division.
 */
void cgl_canvas_fill_rect_soft(cgl_canvas_t *c, cgl_rect_t r, uint8_t feather,
                               cgl_color_t color, uint16_t alpha_q8);

/**
 * Drop shadow of a rectangle: `caster` moved by (dx, dy), grown by `spread`,
 * blurred by `feather`, painted in `color` at `alpha_q8`.
 *
 * It is `cgl_canvas_fill_rect_soft()` on the moved/grown rectangle -- the
 * composition is spelled out here rather than left to each caller because
 * "grown by spread" and "moved by (dx, dy)" are easy to apply in the wrong order
 * and the result looks plausible either way.
 *
 * A shadow is drawn **before** (under) the widget that casts it; it is
 * translucent, so the pixels it covers are the background seen through it, and
 * the part of it hidden by the caster is simply overpainted. See `cgl_shadow`
 * below for the widget that owns this and keeps the damage bookkeeping straight.
 */
void cgl_canvas_shadow_rect(cgl_canvas_t *c, cgl_rect_t caster, int16_t dx, int16_t dy,
                            uint8_t spread, uint8_t feather, cgl_color_t color,
                            uint16_t alpha_q8);

/**
 * Filled disc with a feathered edge -- the shadow of a round button, a soft
 * glow, a "soft dot".
 *
 * The radial edge cannot be separated into two 1-D ramps the way a rectangle can,
 * so the ramp's argument is the **distance** from the centre, which needs a square
 * root. Only the annulus between the two exact radii (`radius -+ feather/2`, a
 * band of width `feather` around the circumference) pays for it: those two
 * boundaries are settled by compares on a doubled-and-squared distance, and
 * inside them the coverage is a flat 256 at the cost of one comparison. So the
 * cost of a soft disc is proportional to its **edge**, not to its area.
 *
 * Two cheaper ways to get the distance were tried and both were wrong, which is
 * why the square root is there: `d ~= (d^2 + r^2) / 2r` and `2d ~= (r^2 - d^2) / r`
 * are tangent approximations at `d = r`, so their error grows as `(d - r)^2` and
 * is unbounded towards the centre. At radius 40 with feather 8 the disc still
 * came out with the right area; at radius 6 with feather 12 the *centre* of the
 * blob had lost 16 % of its coverage. On a band the annulus is a few dozen
 * pixels, so the exact answer is also the affordable one.
 *
 * @param radius    > 0 and <= 20000. 0 is rejected and counted
 *                  (`cgl_blur_rejected()`): a soft disc of radius 0 is not a
 *                  shape, and silently drawing a pixel instead is the class of
 *                  "the effect is subtly not what you asked for" that this
 *                  framework counts rather than hides. The upper bound is where
 *                  the row quantisation (four times the squared distance) would
 *                  wrap -- unreachable on a 320x172 panel.
 * @param feather   > 0; a feather wider than the radius is legal and means "a
 *                  blob" rather than "a disc": there is no interior left, and the
 *                  ink is spread over `radius + feather/2`.
 */
void cgl_canvas_disc_soft(cgl_canvas_t *c, int16_t cx, int16_t cy, int16_t radius,
                          uint8_t feather, cgl_color_t color, uint16_t alpha_q8);

/* --------------------------------------------------------------------------
 * In-band box blur (frosted glass)
 * ------------------------------------------------------------------------ */

/**
 * Separable box blur of the pixels already in the canvas, inside `r`.
 *
 * `CGL_CFG_BLUR_PASSES` (3) horizontal passes followed by as many vertical ones,
 * each pass a true box average over `2*radius+1` samples with a sliding-window
 * accumulator -- one add and one subtract per pixel per pass, and because it is
 * done **in place** with a `2*radius+1` sample ring on the stack, it allocates
 * nothing and needs no scratch buffer.
 *
 * What it blurs is *what is already drawn inside `r`*, and it treats `r`'s own
 * edges as the end of the world (edge-extend): content outside `r` does not leak
 * in. That is the useful reading for a frosted panel -- "blur exactly this
 * rectangle" -- and it also means the result is stable when the panel moves.
 *
 * WARNING: **the vertical passes are confined to the current band.** All the
 * horizontal work is exact (a row is complete in the buffer), but a vertical
 * window reaching above or below the band is found nowhere to read, so it is
 * clamped at the band edge instead. For a region that fits inside one band the
 * result is exact; for a taller one every band boundary introduces a
 * discontinuity, because each band's vertical component starts over from the
 * rows it happens to hold. `CGL_CFG_BAND_H` is 4, so in practice this means:
 *
 *   - a frost **one band tall or less** is exact;
 *   - a taller frost is "blurred per band", which looks right over a smooth
 *     background (a colour ramp, a flat fill -- the common case for a panel
 *     over a page) and shows banding over high-contrast detail (text, a photo);
 *   - raising `CGL_CFG_BAND_H` makes it exact for a proportionally taller
 *     region, at the cost of `CGL_CFG_BAND_H x width x 2` bytes per band buffer
 *     -- the trade-off documented in `cytgl_config.h`.
 *
 * Measured (`tests/blur_host_test.c`, per-band against a full-height canvas, on
 * the 6-bit green channel so the scale is 63): a field varying only along x
 * differs by **0**, only along y by **19**, and a dot grid by **10**. So the
 * limit costs exactly what the geometry says it should -- the vertical detail --
 * and nothing else.
 *
 * Every call whose vertical window was cut by a band boundary rather than by the
 * rectangle's own edge is counted in `cgl_blur_band_clipped()`, so "the frost
 * looks striped" is a number before it is an investigation.
 *
 * Rejected (and counted in `cgl_blur_rejected()`) when: `radius` is 0 (nothing to
 * do) or above `CGL_CFG_BLUR_MAX_RADIUS` (the ring buffer is a stack array of
 * that size, so the limit is real, not stylistic); or a warp is installed on the
 * canvas. A warp maps rows non-linearly, so "the pixel above this one" is not
 * the neighbour the window thinks it is -- blurring through a page-transition
 * deformation would smear along the deformation, which is not what any caller
 * means. The warp is a transition-only mechanism, so a page that wants frost
 * simply gets it in its resting state.
 */
void cgl_canvas_box_blur(cgl_canvas_t *c, cgl_rect_t r, uint8_t radius);

/**
 * Frosted glass: `cgl_canvas_box_blur()` on `r`, then a translucent `scrim`
 * over it. The scrim is what makes it read as glass rather than as a smudge
 * (blur alone leaves the background at full contrast), and doing both in one
 * call keeps the two from being applied to slightly different rectangles.
 *
 * `scrim_alpha_q8 == 0` is a plain blur.
 */
void cgl_canvas_frost(cgl_canvas_t *c, cgl_rect_t r, uint8_t radius,
                      cgl_color_t scrim, uint16_t scrim_alpha_q8);

/**
 * How many `cgl_canvas_box_blur()` calls had their vertical window limited by a
 * band boundary instead of by an edge of the rectangle (see the WARNING above).
 * Normally 0 -- a non-zero value over a region taller than one band is expected,
 * not a bug.
 */
uint32_t cgl_blur_band_clipped(void);

/**
 * How many blur calls were **rejected**: an out-of-range radius, or a pixel blur
 * asked for while a warp was installed. Same role as the framework's other
 * counters -- "the effect did not appear" as a number rather than a guess.
 * Normally 0.
 */
uint32_t cgl_blur_rejected(void);

/* --------------------------------------------------------------------------
 * cgl_shadow -- the widget face of the soft shapes above
 * ------------------------------------------------------------------------ */

/**
 * A **drop shadow** as a widget of its own, placed behind the thing it shadows.
 *
 * Why it is not a decoration of `cgl_panel`
 * ----------------------------------------
 * A shadow is drawn *outside* the frame of the widget that casts it, and every
 * widget has `CGL_WF_CLIP` set by default -- the tree walker sets the canvas clip
 * to the frame before calling `draw`, so a panel physically cannot paint a
 * shadow around itself. Giving the panel the shadow would mean clearing the clip
 * flag, which would then also stop it clipping its **children** to its own box,
 * i.e. trading a correct container for a decoration.
 *
 * So the shadow is a sibling, drawn before the caster. That also makes it the
 * natural owner of the two pieces of bookkeeping a shadow needs and a panel does
 * not:
 *
 *   - **culling**: the walker culls with the widget's frame, so a shadow whose
 *     frame were the caster's box would vanish in the bands that contain only the
 *     halo. This widget's frame is therefore always the **whole reach** of the
 *     shadow (`cgl_shadow_extent()`), recomputed by every setter;
 *   - **damage**: `cgl_widget_invalidate()` only reports `w->frame`, which is the
 *     halo here, so moving a shadow marks old and new halo as damaged -- which is
 *     what makes the bands under the old halo repaint the background that was
 *     showing through it.
 *
 * WARNING: the frame is **derived**; do not set it with `cgl_widget_set_frame()`.
 * Move the shadow with `cgl_shadow_set_caster()`, which is also how it follows
 * the widget it belongs to.
 *
 * WARNING: it must be **earlier among its siblings** than the widget it shadows
 * (draw order = insertion order). Its `event` is NULL, so it never consumes
 * input; `cgl_widget_hit_test()` does report it for a point in the halo, which is
 * a report about visible pixels, not a mistake.
 */
typedef struct
{
    cgl_widget_t base;
    /** The shape casting the shadow, screen coordinates (the same space as frames). */
    cgl_rect_t caster;
    cgl_color_t color;
    int16_t dx;         /**< shadow offset from the caster                */
    int16_t dy;
    uint16_t alpha_q8;  /**< 0..256; 0 draws nothing                      */
    uint8_t spread;     /**< how far the shape is grown before feathering  */
    uint8_t feather;    /**< soft edge width in pixels (0 = a hard shadow) */
    /** > 0: cast by a **disc** of this radius inscribed in `caster` (a round
        button) instead of by the rectangle. Use `cgl_shadow_set_round()`. */
    int16_t round;
} cgl_shadow_t;

void cgl_shadow_init(cgl_shadow_t *s, const char *name, cgl_rect_t caster,
                     int16_t dx, int16_t dy, uint8_t spread, uint8_t feather,
                     cgl_color_t color, uint16_t alpha_q8);

/** The frame the shadow needs: the caster, moved, grown by `spread`, then by
    `feather + 1` (the ramp's own reach plus the pixel the centre of the ramp
    straddles). This is what `cgl_shadow_init()` sets the frame to, and what a
    caller needs to add to its own damage when it moves a caster itself. */
cgl_rect_t cgl_shadow_extent(const cgl_shadow_t *s);

/** Move the shadow's caster (usually "the widget it belongs to moved"). Damages
    the union of the old and the new extent, so calling this alone is enough. */
void cgl_shadow_set_caster(cgl_shadow_t *s, cgl_rect_t caster);

/** Offset / spread / feather together, since they are all geometry and all go
    through the same re-layout. */
void cgl_shadow_set(cgl_shadow_t *s, int16_t dx, int16_t dy, uint8_t spread, uint8_t feather);

/** Colour and opacity. Does not move the shape, so it damages the frame only. */
void cgl_shadow_set_colors(cgl_shadow_t *s, cgl_color_t color, uint16_t alpha_q8);

/** Cast from a disc of `radius` inscribed in the caster instead of from the
    rectangle. `radius <= 0` goes back to the rectangular caster. */
void cgl_shadow_set_round(cgl_shadow_t *s, int16_t radius);

#endif /* CGL_BLUR_H */
