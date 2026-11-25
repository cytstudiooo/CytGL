// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_emitter_view.c
  * @brief   cgl_emitter - the band painter (the module's only file that knows
  *          what a canvas is).
  *
  *  See the file comment in `cgl_emitter_view.h` for the three things this file
  *  has to get right (per-particle alpha, the band cull margin, the canvas width
  *  as the horizontal bound). What is worth adding here is the **cost shape**:
  *
  *      per band      43 bands x 128 particles = 5.5 k pool visits, each one a
  *                    shift and two compares. That is the cull, and it is why the
  *                    pool is scanned rather than a per-band live list being
  *                    maintained (a list pays a removal per death, i.e. per
  *                    particle per step, to save work that is 128 compares wide).
  *      per painted   one ramp sample (a division), then 1..9 blended pixels for
  *      particle      DOT, or one soft disc for GLOW.
  *
  *  The division in the ramp sample is per *painted particle per band*, not per
  *  pixel: a 2 px dot appears in one or two bands, so a full pool costs a few
  *  hundred divisions a frame. That is deliberately different from the rule the
  *  rasterisers follow (no division per pixel) -- see the note in `cgl_blur.c`
  *  about which side of that line a piece of arithmetic falls on.
  ******************************************************************************
  */
#include <ext/cgl_emitter_view.h>

#if CGL_CFG_EMITTER

/**
 * How far outside the band a particle of this draw mode can still reach, in px.
 *
 * DOT is centred on the particle and spans `size` px, so it reaches `size / 2 + 1`
 * (plus one, because `cgl_canvas_dot` puts the extra pixel of an even size on the
 * far side). GLOW reaches the nominal radius plus half its feather. PIXEL reaches
 * nothing.
 */
static int16_t emitter__reach(const cgl_emitter_desc_t *d)
{
    switch (d->draw)
    {
    case CGL_EMITTER_DRAW_DOT:
        return (int16_t)((d->size / 2u) + 1);
    case CGL_EMITTER_DRAW_GLOW:
        /* radius + half the feather, and the feather is size / 2 + 1 (see
           cgl_canvas_disc_soft()): size + (size / 2 + 1) / 2 + 1. */
        return (int16_t)((int32_t)d->size + ((int32_t)(d->size / 2u) + 1) / 2 + 1);
    default:
        return 0;
    }
}

/** Paint one particle. Returns false when it contributed nothing. */
static bool emitter__paint_one(const cgl_emitter_t *e, const cgl_emitter_particle_t *p,
                              cgl_canvas_t *c, int32_t px, int32_t py)
{
    uint16_t color = 0u;
    uint16_t alpha = 0u;

    cgl_emitter_particle_look(e, p, &color, &alpha);

    if (alpha == 0u)
    {
        return false; /* contributes nothing: see the note in the header */
    }

    switch (e->desc.draw)
    {
    case CGL_EMITTER_DRAW_GLOW:
    {
        /* The soft disc wants its ramp width in whole px, and the particle's own
           size is the only sensible answer: a glow's whole point is that its edge
           is not a step. Radius 1 with feather 1 is a 3 px smudge, which is the
           smallest thing that still reads as round. */
        const uint8_t feather = (uint8_t)((e->desc.size / 2u) + 1u);

        cgl_canvas_disc_soft(c, (int16_t)px, (int16_t)py, (int16_t)e->desc.size,
                             feather, (cgl_color_t)color, alpha);
        return true;
    }
    case CGL_EMITTER_DRAW_PIXEL:
        cgl_canvas_pixel_blend_q8(c, (int16_t)px, (int16_t)py, (cgl_color_t)color, alpha);
        return true;
    default:
    {
        const uint8_t size = e->desc.size;

        if (size <= 1u)
        {
            cgl_canvas_pixel_blend_q8(c, (int16_t)px, (int16_t)py, (cgl_color_t)color, alpha);
        }
        else
        {
            const int16_t half = (int16_t)(size >> 1);

            cgl_canvas_fill_rect_blend_q8(c,
                                          cgl_rect_wh((int16_t)(px - half), (int16_t)(py - half),
                                                      (int16_t)size, (int16_t)size),
                                          (cgl_color_t)color, alpha);
        }
        return true;
    }
    }
}

uint16_t cgl_emitter_view_draw_band(const cgl_emitter_t *e, cgl_canvas_t *c,
                                    int16_t band_y0, int16_t band_y1)
{
    uint16_t painted = 0u;
    uint16_t i;
    int16_t reach;
    int32_t width;

    if ((e == NULL) || (c == NULL))
    {
        return 0u;
    }

    /* The canvas is the authority on how wide the window is (see 3. in the header):
       a dot may overhang the right edge by its own size and still touch the window. */
    width = (int32_t)c->width;
    reach = emitter__reach(&e->desc);

    for (i = 0u; i < (uint16_t)CGL_EMITTER_MAX; i++)
    {
        const cgl_emitter_particle_t *p = &e->particle[i];
        int32_t px;
        int32_t py;

        if (p->life == 0u)
        {
            continue;
        }

        px = cgl_emitter_px(p->x);
        py = cgl_emitter_px(p->y);

        /* The band test carries the particle's own reach as the margin; the
           horizontal one carries the same margin against the canvas width. */
        if ((py + (int32_t)reach < (int32_t)band_y0) || (py - (int32_t)reach >= (int32_t)band_y1))
        {
            continue;
        }
        if ((px < -(int32_t)reach) || (px > (width + (int32_t)reach)))
        {
            continue;
        }

        if (emitter__paint_one(e, p, c, px, py))
        {
            painted++;
        }
    }

    return painted;
}

#endif /* CGL_CFG_EMITTER */
