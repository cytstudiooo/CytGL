// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_emitter_view.h
  * @brief   cgl_emitter - the half that knows the canvas: paint the particles of
  *          one emitter into one band.
  *
  *  Why this is a separate file from the engine
  *  -------------------------------------------
  *  `cgl_emitter.[ch]` is deliberately free of every framework type, so the spawn,
  *  the integration, the collision and the colour ramp can be built and unit tested
  *  with no UI framework in the graph at all. Painting cannot be: it needs
  *  `cgl_canvas_t` and a colour. The dependency points **one way** -- the painter
  *  may include the engine, never the other way round:
  *
  *      cgl_emitter_view.h   -> cgl_canvas.h, cgl_blur.h, cgl_emitter.h
  *      cgl_emitter.h        -> nothing but <stdint.h>/<stdbool.h>/<stddef.h>
  *                              plus the module's own cgl_ext_basis.h
  *
  *  There is no widget type here on purpose, which is the same call
  *  `cgl_particles_view.h` makes: a widget means owning page state, and what the
  *  module owes a caller is "here is the pool, here is how to paint one band of
  *  it". A page that wants an emitter widget wraps four lines around this.
  *
  *  The three things the painter has to get right
  *  ---------------------------------------------
  *  1. **Per-particle alpha**, so a particle fades out over its life instead of
  *     popping. That rules out `cgl_canvas_dot()` and `cgl_canvas_pixel()`, which
  *     are opaque byte stores and do not consult the canvas' ink alpha (see the
  *     field comment in `cgl_canvas.h`). The blended doors are
  *     `cgl_canvas_fill_rect_blend_q8()` / `cgl_canvas_pixel_blend_q8()` /
  *     `cgl_canvas_disc_soft()`, and they take the alpha as an **argument**, so
  *     there is no canvas state to set and restore per particle.
  *  2. **The band cull margin is the particle's own size**, not zero. A 3 px dot
  *     whose centre is one row above the band still has rows inside it, and
  *     dropping it leaves a visible seam every `CGL_CFG_BAND_H` rows. This was a
  *     real defect in the particles painter and the note there is what the test
  *     that pins it came from.
  *  3. **The horizontal cull uses the canvas width, not the panel width.** They are
  *     the same number for the framework's band canvas, but reading it from the
  *     canvas means the painter also works for a sub-view, and it keeps the module
  *     free of `CGL_CFG_SCREEN_W`.
  *
  *  The off switch
  *  --------------
  *  `CGL_CFG_EMITTER 0` (cgl_emitter_config.h) empties this translation unit
  *  together with the engine's, for a build that collects its sources per directory
  *  and therefore compiles it whether or not anybody calls into it.
  ******************************************************************************
  */
#ifndef CGL_EMITTER_VIEW_H
#define CGL_EMITTER_VIEW_H

#include <cytgl/cgl_types.h>
#include <cytgl/cgl_canvas.h>
#include <cytgl/cgl_blur.h> /* cgl_canvas_disc_soft(), for CGL_EMITTER_DRAW_GLOW */

#include <ext/cgl_emitter.h>

/**
 * Paint every particle of `e` that lands in the band `[band_y0, band_y1)` (screen
 * px) into `c`.
 *
 * Must be called **once per band**, in increasing band order -- that is the order a
 * band renderer walks. There is no depth sort and there is no z-buffer: this is a
 * 2D screen-space system, so painting the pool in order means a later particle
 * covers an earlier one, which is exactly right for a burst (the particles thrown
 * last are the ones in front as far as the picture is concerned).
 *
 * What each particle looks like comes from `cgl_emitter_particle_look()` -- the
 * colour ramp sampled at the particle's own age -- and how it is drawn comes from
 * `desc.draw` / `desc.size`:
 *
 *      CGL_EMITTER_DRAW_PIXEL   one blended pixel. The cheapest; a fine drizzle.
 *      CGL_EMITTER_DRAW_DOT     a `size` x `size` blended square. A spark.
 *      CGL_EMITTER_DRAW_GLOW    a soft round glow of radius `size`
 *                               (`cgl_canvas_disc_soft()`), which is what makes an
 *                               ember read as a volume. It costs a square root per
 *                               particle, so it is for a handful, not for 128.
 *
 * A particle whose alpha rounds to **0 is skipped entirely** -- it would contribute
 * nothing, and skipping is what makes the ramp's end stop of alpha 0 a real
 * fade-out rather than a fade-out plus a write of the background colour.
 *
 * @return the number of particles actually painted (a HUD readout, and the cheap
 *         way for a test to prove "this band drew something").
 */
uint16_t cgl_emitter_view_draw_band(const cgl_emitter_t *e, cgl_canvas_t *c,
                                    int16_t band_y0, int16_t band_y1);

#endif /* CGL_EMITTER_VIEW_H */
