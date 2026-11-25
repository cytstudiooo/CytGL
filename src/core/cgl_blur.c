// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_blur.c
  * @brief   LCD UI framework - soft shapes, shadows and in-band box blur.
  *
  *  cgl_blur.h explains why this is "blur the geometry" first and "blur the
  *  pixels" second. This file is the arithmetic.
  *
  *  Three things are worth knowing before reading the code:
  *
  *   1. **The ramps are half-pixel centred.** An inclusive span [lo, hi] has its
  *      boundary at `lo - 0.5`, so the distance used by the ramp is measured
  *      from the *pixel centre* and carries that half pixel in its "+1". Getting
  *      this wrong shifts a whole soft edge half a pixel, which on a shadow is
  *      invisible in every direction except "the shadow is not symmetric with
  *      the box", i.e. exactly the kind of bug that survives review.
  *   2. **The interior never divides.** Both soft primitives decide "fully
  *      covered" with comparisons first; only the ~2*feather pixels of the two
  *      ramps reach a division. That is what keeps a full-screen soft edge
  *      affordable.
  *   3. **The pixel blur is in place.** Each pass keeps a `2r+1` sample ring on
  *      the stack and writes over the row as it goes, relying on the fact that
  *      the sample *entering* the window is r+1 positions ahead of the pixel
  *      being written -- so it has not been overwritten yet.
  ******************************************************************************
  */
#include <cytgl/cgl_blur.h>
#include <cytgl/cgl_math.h>

static uint32_t s_band_clipped = 0u;
static uint32_t s_rejected = 0u;

uint32_t cgl_blur_band_clipped(void)
{
    return s_band_clipped;
}

uint32_t cgl_blur_rejected(void)
{
    return s_rejected;
}

/* -------------------------------------------------------------------------- */
/* soft-edge arithmetic                                                       */
/* -------------------------------------------------------------------------- */

/**
 * smoothstep, Q8 in, Q8 out: 0 -> 0, 128 -> 128, 256 -> 256, monotone, flat at
 * both ends.
 *
 * The identity that makes it the right ramp here is `s(t) + s(256-t) == 256`.
 * With two ramps facing each other across a shape, "entering" and "leaving" then
 * sum to exactly one pixel of ink, so a feathered rectangle covers exactly as
 * much area as a hard one of the same size. A shadow that is *nearly* the right
 * weight is a different grey than its neighbour, and no screenshot would say so --
 * so this is worth pinning down rather than approximating.
 *
 * The flat ends are the other reason (a linear ramp's corners are Mach bands,
 * and on a soft shadow they read as a second rectangular edge just outside the
 * first). `t*t*(3*256 - 2t) <= 256*256*768`, so the product cannot overflow
 * uint32 and `>> 16` is the Q8 answer.
 */
static uint16_t blur__smooth_q8(uint16_t t_q8)
{
    uint32_t t = (uint32_t)t_q8;

    return (uint16_t)((t * t * ((3u * 256u) - (2u * t))) >> 16);
}

/**
 * One half of a soft edge, Q8: 0 well outside, 256 well inside, smoothstep
 * across.
 *
 * `d_q1` is twice the signed distance from the sample to the edge's boundary, in
 * half-pixels, plus one -- i.e. `2*(p - edge) + 1`. The "+1" is the half pixel
 * that puts the ramp's centre on the boundary between two pixel columns (see the
 * file comment). `f` is the feather in whole pixels and is never 0 here (every
 * caller screens that out first).
 */
static uint16_t blur__ramp_q8(int32_t d_q1, uint8_t f)
{
    int32_t u = ((d_q1 + (int32_t)f) * 256) / (2 * (int32_t)f);

    if (u <= 0)
    {
        return 0u;
    }
    if (u >= 256)
    {
        return 256u;
    }
    return blur__smooth_q8((uint16_t)u);
}

/**
 * Coverage, Q8, of the coordinate `p` against the inclusive span [lo, hi]
 * feathered by `f`.
 *
 * The two comparisons at the top are the whole performance story: they answer
 * "deep inside" and "well outside" without touching a division, so the cost of a
 * soft edge is proportional to its **boundary**, not to its area. `dl >= f` is
 * exactly `2(p-lo)+1 >= f`, i.e. `p >= lo + (f-1)/2`, i.e. "the ramp has already
 * reached full coverage by the time it gets here".
 *
 * The two ramps are combined with `min`, which is the exact 1-D profile of a box
 * convolution of a step (a trapezoid); a product would darken the corners of a
 * soft rectangle, which is the opposite of what a blur does.
 */
static uint16_t blur__cov1d(int32_t p, int32_t lo, int32_t hi, uint8_t f)
{
    int32_t dl;
    int32_t dr;

    if (f == 0u)
    {
        return ((p >= lo) && (p <= hi)) ? 256u : 0u;
    }

    dl = (2 * (p - lo)) + 1;
    dr = (2 * (hi - p)) + 1;

    if ((dl >= (int32_t)f) && (dr >= (int32_t)f))
    {
        return 256u; /* interior */
    }
    if (((dl + (int32_t)f) <= 0) || ((dr + (int32_t)f) <= 0))
    {
        return 0u; /* beyond the ramp's reach, so not even a partial pixel */
    }
    {
        uint16_t a = blur__ramp_q8(dl, f);
        uint16_t b = blur__ramp_q8(dr, f);

        return (a < b) ? a : b;
    }
}

/**
 * The part of the canvas a primitive may write, in **primitive** coordinates.
 *
 * `cgl_canvas_src_window()` answers "which source-space pixels can still reach
 * this band" in screen coordinates; subtracting the pan puts it in the caller's
 * coordinate system. With no warp that is simply the clip window, and it is what
 * keeps a 400 px soft edge down to the four rows of the band. With a warp it is
 * the pre-image, and it is what keeps a shadow from walking its whole box in all
 * 43 bands of a page transition.
 */
static cgl_rect_t blur__reach(const cgl_canvas_t *c)
{
    cgl_point_t pan = cgl_canvas_get_pan(c);
    cgl_point_t inv;

    inv.x = (int16_t)(0 - pan.x);
    inv.y = (int16_t)(0 - pan.y);
    return cgl_rect_translate(cgl_canvas_src_window(c), inv);
}

/**
 * One resolved pixel: `cov` is the **final** Q8 coverage, ink alpha already
 * folded in (in the general path the canvas folds it, so there `cov` carries only
 * the caller's alpha -- see the two call sites).
 *
 * `row != NULL` means the flat path: no warp, so the row pointer is valid for
 * every column and the whole walk costs one index. `row == NULL` means a warp is
 * installed, and then the destination of a pixel is a function of both
 * coordinates; that resolution belongs to the canvas, which is the only thing
 * that knows the deformation. This is the same flat/general split
 * `cgl_canvas_line_thick()` and `cgl_canvas_arc()` use, for the same reason.
 */
CGL_AINLINE void blur__put(cgl_canvas_t *c, cgl_color_t *row, int32_t x, int32_t y,
                           int32_t sx, cgl_color_t color, uint32_t cov)
{
    if (row != NULL)
    {
        row[(int16_t)sx] = (cov >= 256u)
                               ? color
                               : cgl_color_blend_q8(row[(int16_t)sx], color, (uint16_t)cov);
    }
    else
    {
        cgl_canvas_pixel_blend_q8(c, (int16_t)x, (int16_t)y, color, (uint16_t)cov);
    }
}

/**
 * Clamp a Q8 opacity to the one range every blend in the framework means.
 * Above 256 is not "more opaque", it is a caller that computed an alpha wrongly,
 * and the difference between 256 and 300 is the difference between "opaque" and
 * "wrapping around in the channel arithmetic".
 */
static uint16_t blur__alpha_q8(uint16_t a)
{
    return (a > (uint16_t)CGL_CANVAS_INK_OPAQUE) ? (uint16_t)CGL_CANVAS_INK_OPAQUE : a;
}

/* -------------------------------------------------------------------------- */
/* soft shapes                                                                */
/* -------------------------------------------------------------------------- */

void cgl_canvas_fill_rect_soft(cgl_canvas_t *c, cgl_rect_t r, uint8_t feather,
                               cgl_color_t color, uint16_t alpha_q8)
{
    cgl_rect_t k;
    cgl_point_t pan;
    cgl_color_t *(*row_at)(const cgl_canvas_t *, int16_t);
    bool flat;
    int32_t a;
    int32_t y;

    if ((c == NULL) || (alpha_q8 == 0u) || cgl_rect_is_empty(r))
    {
        return;
    }
    alpha_q8 = blur__alpha_q8(alpha_q8);

    /* Anything the ramp can reach, cut down to what this band can see. */
    k = cgl_rect_intersect(cgl_rect_inflate(r, (int16_t)feather), blur__reach(c));
    if (cgl_rect_is_empty(k))
    {
        return;
    }

    pan = cgl_canvas_get_pan(c);
    flat = (cgl_canvas_get_warp(c) == NULL);
    row_at = flat ? cgl_canvas_row : NULL;
    /* The ink alpha is multiplied in **once** here rather than per pixel: it is
       state, not an argument, and folding it into the loop would be a multiply
       per pixel for a number that cannot change inside one call. In the general
       path it is left out, because cgl_canvas_pixel_blend_q8() applies it (once)
       on the way to the framebuffer -- folding it here as well would square it. */
    a = flat ? (int32_t)(((uint32_t)alpha_q8 * (uint32_t)cgl_canvas_get_ink_alpha(c)) >> 8)
             : (int32_t)alpha_q8;
    if (a == 0)
    {
        return;
    }

    for (y = k.y0; y <= k.y1; y++)
    {
        uint16_t vy = blur__cov1d(y, r.y0, r.y1, feather);
        cgl_color_t *row;
        int32_t x;

        if (vy == 0u)
        {
            continue; /* above or below the ramp's reach: not one pixel of this row */
        }
        row = flat ? row_at(c, (int16_t)(y + (int32_t)pan.y)) : NULL;
        if (flat && (row == NULL))
        {
            continue;
        }
        for (x = k.x0; x <= k.x1; x++)
        {
            uint16_t vx = blur__cov1d(x, r.x0, r.x1, feather);
            uint32_t cov;

            if (vx == 0u)
            {
                continue;
            }
            cov = ((uint32_t)vx * (uint32_t)vy) >> 8; /* separable: row x column */
            cov = (cov * (uint32_t)a) >> 8;
            if (cov == 0u)
            {
                continue;
            }
            blur__put(c, row, x, y, x + (int32_t)pan.x, color, cov);
        }
    }
}

void cgl_canvas_shadow_rect(cgl_canvas_t *c, cgl_rect_t caster, int16_t dx, int16_t dy,
                            uint8_t spread, uint8_t feather, cgl_color_t color,
                            uint16_t alpha_q8)
{
    cgl_point_t d;
    cgl_rect_t shape;

    d.x = dx;
    d.y = dy;
    /* Move first, then grow. Growing first would spread the shadow towards the
       caster as well, which is a different (and wrong) shape: `spread` is "the
       shadow is bigger than the box", not "the box is smaller than its shadow". */
    shape = cgl_rect_translate(caster, d);
    if (spread != 0u)
    {
        shape = cgl_rect_inflate(shape, (int16_t)spread);
    }
    cgl_canvas_fill_rect_soft(c, shape, feather, color, alpha_q8);
}

void cgl_canvas_disc_soft(cgl_canvas_t *c, int16_t cx, int16_t cy, int16_t radius,
                          uint8_t feather, cgl_color_t color, uint16_t alpha_q8)
{
    cgl_rect_t k;
    cgl_point_t pan;
    int32_t r = (int32_t)radius;
    int32_t f = (int32_t)feather;
    int32_t reach;
    int32_t reach2;
    int32_t in_q;  /* 2 * the inner radius of the ramp (coverage reaches 256)  */
    int32_t out_q; /* 2 * the outer radius of the ramp (coverage leaves 0)      */
    int32_t in2;   /* in_q^2  -- compared against 4*d^2                        */
    int32_t out2;
    bool flat;
    int32_t a;
    int32_t y;

    if ((c == NULL) || (alpha_q8 == 0u))
    {
        return;
    }
    if ((radius < 1) || ((int32_t)radius > 20000))
    {
        /* A soft disc of radius 0 is not a shape, and drawing one pixel instead
           is the sort of silent substitution this framework counts rather than
           hides ("my round shadow is a dot" is otherwise a puzzle). The upper
           bound is not stylistic either: the row quantisation multiplies the
           squared distance by four, so this is the point past which the
           arithmetic would wrap -- on a 320x172 panel it is unreachable. */
        s_rejected++;
        return;
    }
    alpha_q8 = blur__alpha_q8(alpha_q8);

    /* Everything below is measured in **quarter pixels**: the distance compares
       are done on `4*d^2` against the squares of `2*(r -+ f/2)`, which is exact
       (the half cancels) and keeps the thresholds on the exact radii rather than
       on conservative ones. The guard above bounds `4*d^2` well inside uint32. */
    reach = r + f;
    reach2 = reach * reach;
    in_q = 2 * r - f;  /* 2 * the inner radius; <= 0 means "no interior at all" */
    out_q = 2 * r + f; /* 2 * the outer radius */
    in2 = in_q * in_q;
    out2 = out_q * out_q;

    k = cgl_rect_intersect(cgl_rect((int16_t)((int32_t)cx - reach), (int16_t)((int32_t)cy - reach),
                                    (int16_t)((int32_t)cx + reach), (int16_t)((int32_t)cy + reach)),
                           blur__reach(c));
    if (cgl_rect_is_empty(k))
    {
        return;
    }

    pan = cgl_canvas_get_pan(c);
    flat = (cgl_canvas_get_warp(c) == NULL);
    a = flat ? (int32_t)(((uint32_t)alpha_q8 * (uint32_t)cgl_canvas_get_ink_alpha(c)) >> 8)
             : (int32_t)alpha_q8;
    if (a == 0)
    {
        return;
    }

    for (y = k.y0; y <= k.y1; y++)
    {
        int32_t dy = y - (int32_t)cy;
        int32_t dy2 = dy * dy;
        int32_t half;
        int32_t x0;
        int32_t x1;
        int32_t x;
        cgl_color_t *row;

        if (dy2 >= reach2)
        {
            continue;
        }
        /* The row's span comes from the **outer** radius: the ramp reaches
           f/2 beyond `radius`, so a row that misses the disc can still carry a
           partial pixel of it. */
        half = (int32_t)cgl_math_isqrt((uint32_t)(reach2 - dy2));
        x0 = (int32_t)cx - half;
        x1 = (int32_t)cx + half;
        if (x0 < k.x0)
        {
            x0 = k.x0;
        }
        if (x1 > k.x1)
        {
            x1 = k.x1;
        }

        row = flat ? cgl_canvas_row(c, (int16_t)(y + (int32_t)pan.y)) : NULL;
        if (flat && (row == NULL))
        {
            continue;
        }

        for (x = x0; x <= x1; x++)
        {
            int32_t dx = x - (int32_t)cx;
            int32_t d2 = (dx * dx) + dy2;
            int32_t d4 = d2 * 4;
            uint16_t cov;

            /* The two ends of the ramp are exact circles, and deciding them costs
               two compares on a doubled-and-squared distance. Only the annulus
               between them -- `(r-f/2, r+f/2)`, a band of width f around the
               circumference -- reaches the square root, and that is the whole
               reason the cost of a soft disc is proportional to its edge and not
               to its area. */
            if ((in_q > 0) && (d4 <= in2))
            {
                cov = 256u;
            }
            else if (d4 >= out2)
            {
                continue;
            }
            else
            {
                /* Exact distance, in half-pixels: `sqrt(4*d^2)` is `2*d`, and the
                   ramp's argument is `2*(r - d)`, i.e. 0 exactly on the edge (a
                   coverage of 128), +f at the inner end and -f at the outer one.

                   WARNING: two cheaper forms were tried and both were wrong, in a
                   way worth recording. `d ~= (d^2 + r^2) / 2r` and `2d ~=
                   (r^2 - d^2) / r` are tangent approximations at d = r, so their
                   error grows as (d-r)^2 (1.3 px at radius 40, feather 8) and is
                   unbounded towards the centre. That is invisible at radius 40 --
                   where the tangent form is good enough that the disc comes out
                   with the right area -- and blatant at radius 6 with feather 12,
                   where the centre of the blob lost 16 % of its coverage. One
                   tiered ladder of "estimate here, exact there" would have to
                   pick the crossover as a function of r and f; a square root on
                   the annulus only is both simpler and exactly right, and on a
                   4-row band it is a few dozen calls, not thousands. */
                int32_t d_q1 = (2 * r) - (int32_t)cgl_math_isqrt((uint32_t)d4);

                cov = blur__ramp_q8(d_q1, feather);
            }
            if (cov == 0u)
            {
                continue;
            }
            {
                uint32_t cov_a = (((uint32_t)cov * (uint32_t)a) >> 8);

                if (cov_a == 0u)
                {
                    continue;
                }
                blur__put(c, row, x, y, x + (int32_t)pan.x, color, cov_a);
            }
        }
    }
}

/* -------------------------------------------------------------------------- */
/* in-band box blur                                                           */
/* -------------------------------------------------------------------------- */

#define BLUR__WIN_MAX ((CGL_CFG_BLUR_MAX_RADIUS * 2) + 1)

/** The rows of one band, screen coordinates (the canvas has no helper for it). */
static cgl_rect_t blur__band(const cgl_canvas_t *c)
{
    return cgl_rect(0, c->origin_y, (int16_t)(c->width - 1),
                    (int16_t)((int32_t)c->origin_y + (int32_t)c->height - 1));
}

/**
 * One window's three channel sums.
 *
 * It is not one packed sum, and that is the whole point of this type. Averaging
 * packed RGB565 values by dividing the packed integer is **wrong**, and wrong in
 * a way that looks like a brightness bug rather than an arithmetic one: the red
 * field's division remainder leaks into the green field. One white pixel averaged
 * over 3x3 through a packed divide gives (0xFFFF + 4) / 9 = 0x1C72, whose green
 * channel is 35 -- against the correct 63/9 = 7. The measured effect on an
 * impulse was a total green ink of 1814 where the input held 63, i.e. the blur
 * *created* ink. The channels are packed side by side in one integer with no
 * carry room between them, and an average is a carry.
 */
typedef struct
{
    int32_t r;
    int32_t g;
    int32_t b;
} blur__sum_t;

#define BLUR__CH_R(c) ((int32_t)(((c) >> 11) & 0x1Fu))
#define BLUR__CH_G(c) ((int32_t)(((c) >> 5) & 0x3Fu))
#define BLUR__CH_B(c) ((int32_t)((c) & 0x1Fu))

/** Add (`sign` = +1) or remove (`sign` = -1) one sample from a window sum. */
CGL_AINLINE void blur__acc(blur__sum_t *s, cgl_color_t c, int32_t sign)
{
    s->r += sign * BLUR__CH_R(c);
    s->g += sign * BLUR__CH_G(c);
    s->b += sign * BLUR__CH_B(c);
}

/**
 * The window mean, per channel. `recip` is `65536 / n`, computed once per pass:
 * the sums are at most `channel_max * n`, so the product fits in 32 bits, and the
 * `+ 32768` before the shift is round-to-nearest. That rounding is also what makes
 * a constant field **exactly** invariant -- `(n*c*recip + 32768) >> 16 == c` for
 * every `c` -- which a truncating average is not: it would lose one LSB per pass,
 * three LSBs per blur, and the "slightly darker rectangle" would be blamed on the
 * screen.
 */
CGL_AINLINE cgl_color_t blur__avg(const blur__sum_t *s, uint32_t recip)
{
    uint32_t r = (((uint32_t)s->r * recip) + 32768u) >> 16;
    uint32_t g = (((uint32_t)s->g * recip) + 32768u) >> 16;
    uint32_t b = (((uint32_t)s->b * recip) + 32768u) >> 16;

    return (cgl_color_t)((r << 11) | (g << 5) | b);
}

/**
 * One horizontal box pass over [k.x0, k.x1] of every row of `k`, in place.
 *
 * `win` is the sample ring: at the start it holds the window for the column
 * `k.x0`, i.e. positions `k.x0 - radius .. k.x0 + radius` with out-of-range
 * positions clamped to the region's own edges (edge-extend, which is what "blur
 * exactly this rectangle" means). Advancing one column is then one subtract, one
 * store, one add.
 *
 * WARNING: the clamp is at **k**, not at the band. k is the region intersected
 * with the clip window; a caller whose region is cut by the clip window gets the
 * clip window's edge treated as an edge of the world, which is the only thing it
 * can get -- the pixels outside it are not this primitive's to average.
 */
static void blur__row_pass(cgl_canvas_t *c, cgl_rect_t k, uint8_t radius)
{
    cgl_color_t win[BLUR__WIN_MAX];
    int32_t n = (2 * (int32_t)radius) + 1;
    uint32_t recip = 65536u / (uint32_t)n;
    int32_t y;

    if (cgl_rect_width(k) <= 1)
    {
        return; /* a single column has no neighbours to average */
    }

    for (y = k.y0; y <= k.y1; y++)
    {
        cgl_color_t *row = cgl_canvas_row(c, (int16_t)y);
        blur__sum_t acc;
        int32_t head = 0;
        int32_t i;
        int32_t x;

        if (row == NULL)
        {
            continue;
        }
        acc.r = 0;
        acc.g = 0;
        acc.b = 0;
        for (i = 0; i < n; i++)
        {
            int32_t s = (k.x0 - (int32_t)radius) + i;

            if (s < k.x0)
            {
                s = k.x0;
            }
            if (s > k.x1)
            {
                s = k.x1;
            }
            win[i] = row[s];
            blur__acc(&acc, win[i], 1);
        }
        row[k.x0] = blur__avg(&acc, recip);
        for (x = k.x0 + 1; x <= k.x1; x++)
        {
            int32_t s = x + (int32_t)radius;

            if (s > k.x1)
            {
                s = k.x1;
            }
            /* The sample entering is radius+1 columns ahead of the one being
               written, so it has not been overwritten yet -- and that is the
               entire reason this pass needs no copy of the row. */
            blur__acc(&acc, win[head], -1);
            win[head] = row[s];
            blur__acc(&acc, win[head], 1);
            head++;
            if (head >= n)
            {
                head = 0;
            }
            row[x] = blur__avg(&acc, recip);
        }
    }
}

/**
 * One vertical box pass over [k.y0, k.y1] of every column of `k`, in place.
 *
 * Same accumulator, same in-place argument, one difference: the rows are reached
 * through a base pointer and a stride, because a column walk is a strided walk.
 * `k` is inside one band by construction (cgl_canvas_box_blur() intersects with
 * the band rect), so the base pointer is valid for `k.y0` and every row down to
 * `k.y1` is in the buffer.
 */
static void blur__col_pass(cgl_canvas_t *c, cgl_rect_t k, uint8_t radius)
{
    cgl_color_t win[BLUR__WIN_MAX];
    int32_t n = (2 * (int32_t)radius) + 1;
    uint32_t recip = 65536u / (uint32_t)n;
    int32_t w = (int32_t)c->width;
    cgl_color_t *base;
    int32_t x;

    if (cgl_rect_height(k) <= 1)
    {
        return;
    }

    base = c->buf + ((uint32_t)(k.y0 - c->origin_y) * (uint32_t)c->width);

    for (x = k.x0; x <= k.x1; x++)
    {
        blur__sum_t acc;
        int32_t head = 0;
        int32_t i;
        int32_t y;

        acc.r = 0;
        acc.g = 0;
        acc.b = 0;
        for (i = 0; i < n; i++)
        {
            int32_t s = (k.y0 - (int32_t)radius) + i;

            if (s < k.y0)
            {
                s = k.y0;
            }
            if (s > k.y1)
            {
                s = k.y1;
            }
            win[i] = base[((s - k.y0) * w) + x];
            blur__acc(&acc, win[i], 1);
        }
        base[x] = blur__avg(&acc, recip);
        for (y = k.y0 + 1; y <= k.y1; y++)
        {
            int32_t s = y + (int32_t)radius;

            if (s > k.y1)
            {
                s = k.y1;
            }
            blur__acc(&acc, win[head], -1);
            win[head] = base[((s - k.y0) * w) + x];
            blur__acc(&acc, win[head], 1);
            head++;
            if (head >= n)
            {
                head = 0;
            }
            base[((y - k.y0) * w) + x] = blur__avg(&acc, recip);
        }
    }
}

void cgl_canvas_box_blur(cgl_canvas_t *c, cgl_rect_t r, uint8_t radius)
{
    cgl_rect_t band;
    cgl_rect_t k;
    cgl_point_t pan;
    uint8_t pass;

    if ((c == NULL) || cgl_rect_is_empty(r) || (radius == 0u))
    {
        return;
    }
    if (radius > (uint8_t)CGL_CFG_BLUR_MAX_RADIUS)
    {
        /* Not clamped: the sample ring is a stack array of that size, so the limit
           is physical -- and a blur that quietly came out sharper than asked for
           is indistinguishable from "the parameter does nothing". */
        s_rejected++;
        return;
    }
    if (cgl_canvas_get_warp(c) != NULL)
    {
        /* Under a warp "the pixel above this one" is not the neighbour the window
           thinks it is, so blurring would smear along the deformation. A warp
           exists only during a page transition, so this costs a page nothing. */
        s_rejected++;
        return;
    }

    pan = cgl_canvas_get_pan(c);
    band = blur__band(c);
    k = cgl_rect_intersect(cgl_rect_translate(r, pan), cgl_rect_intersect(c->clip, band));
    if (cgl_rect_is_empty(k))
    {
        return;
    }

    /* The one thing this primitive cannot do exactly: a vertical window that
       needs rows the band does not hold. Counted, because on a high-contrast
       background it is a seam every CGL_CFG_BAND_H rows and "the frost came out
       striped" should be a number before it is an investigation. */
    if (((int32_t)r.y0 + (int32_t)pan.y < (int32_t)band.y0) ||
        ((int32_t)r.y1 + (int32_t)pan.y > (int32_t)band.y1))
    {
        s_band_clipped++;
    }

    for (pass = 0u; pass < (uint8_t)CGL_CFG_BLUR_PASSES; pass++)
    {
        blur__row_pass(c, k, radius);
        blur__col_pass(c, k, radius);
    }
}

void cgl_canvas_frost(cgl_canvas_t *c, cgl_rect_t r, uint8_t radius,
                      cgl_color_t scrim, uint16_t scrim_alpha_q8)
{
    cgl_canvas_box_blur(c, r, radius);
    if (scrim_alpha_q8 != 0u)
    {
        cgl_canvas_fill_rect_blend_q8(c, r, scrim, scrim_alpha_q8);
    }
}

/* -------------------------------------------------------------------------- */
/* cgl_shadow                                                                 */
/* -------------------------------------------------------------------------- */

static bool blur__same_rect(cgl_rect_t a, cgl_rect_t b)
{
    return (a.x0 == b.x0) && (a.y0 == b.y0) && (a.x1 == b.x1) && (a.y1 == b.y1);
}

/** The shape that is actually blurred: the caster moved, then grown. */
static cgl_rect_t shadow__shape(const cgl_shadow_t *s)
{
    cgl_point_t d;
    cgl_rect_t r;

    d.x = s->dx;
    d.y = s->dy;
    r = cgl_rect_translate(s->caster, d);
    if (s->spread != 0u)
    {
        r = cgl_rect_inflate(r, (int16_t)s->spread);
    }
    return r;
}

cgl_rect_t cgl_shadow_extent(const cgl_shadow_t *s)
{
    if (s == NULL)
    {
        return cgl_rect_none();
    }
    if (s->round > 0)
    {
        /* The disc's reach is its radius plus spread plus feather, from the
           caster's centre. "+1" covers the pixel the ramp's centre straddles. */
        int32_t reach = (int32_t)s->round + (int32_t)s->spread + (int32_t)s->feather + 1;
        int32_t cx = (((int32_t)s->caster.x0 + (int32_t)s->caster.x1) / 2) + (int32_t)s->dx;
        int32_t cy = (((int32_t)s->caster.y0 + (int32_t)s->caster.y1) / 2) + (int32_t)s->dy;

        return cgl_rect((int16_t)(cx - reach), (int16_t)(cy - reach),
                        (int16_t)(cx + reach), (int16_t)(cy + reach));
    }
    {
        cgl_rect_t r = shadow__shape(s);

        if (s->feather != 0u)
        {
            r = cgl_rect_inflate(r, (int16_t)((int32_t)s->feather + 1));
        }
        return r;
    }
}

/**
 * Recompute the frame from the shadow's geometry and damage old **and** new.
 *
 * The frame is the widget's whole reach, and that is not a convenience: the tree
 * walker culls with the frame, so a shadow whose frame were the caster's box
 * would silently disappear in the bands that hold nothing but the halo. And the
 * damage has to be the union, because the halo that was showing the background
 * through it is *outside* the new frame -- marking only the new one leaves the
 * old shadow on the panel, which is the "a shadow that does not come off" bug.
 */
static void shadow__regear(cgl_shadow_t *s)
{
    cgl_rect_t before = s->base.frame;
    cgl_rect_t after = cgl_shadow_extent(s);

    s->base.frame = after;
    if (!blur__same_rect(before, after))
    {
        cgl_widget_invalidate_rect(cgl_rect_union(before, after));
    }
}

static void shadow__draw(cgl_widget_t *w, cgl_canvas_t *c)
{
    const cgl_shadow_t *s = (const cgl_shadow_t *)w;

    if (s->alpha_q8 == 0u)
    {
        return;
    }
    if (s->round > 0)
    {
        int32_t cx = (((int32_t)s->caster.x0 + (int32_t)s->caster.x1) / 2) + (int32_t)s->dx;
        int32_t cy = (((int32_t)s->caster.y0 + (int32_t)s->caster.y1) / 2) + (int32_t)s->dy;

        cgl_canvas_disc_soft(c, (int16_t)cx, (int16_t)cy,
                             (int16_t)((int32_t)s->round + (int32_t)s->spread),
                             s->feather, s->color, s->alpha_q8);
        return;
    }
    cgl_canvas_shadow_rect(c, s->caster, s->dx, s->dy, s->spread, s->feather,
                           s->color, s->alpha_q8);
}

static const cgl_widget_vt_t shadow__vt = {
    .type = "shadow",
    .draw = shadow__draw,
    .update = NULL,
    /* Input-transparent on purpose: a shadow never consumes an event, so an
       event that lands on the halo still reaches whatever is behind it in the
       dispatch order. */
    .event = NULL,
};

void cgl_shadow_init(cgl_shadow_t *s, const char *name, cgl_rect_t caster,
                     int16_t dx, int16_t dy, uint8_t spread, uint8_t feather,
                     cgl_color_t color, uint16_t alpha_q8)
{
    if (s == NULL)
    {
        return;
    }
    s->caster = caster;
    s->color = color;
    s->dx = dx;
    s->dy = dy;
    s->alpha_q8 = blur__alpha_q8(alpha_q8);
    s->spread = spread;
    s->feather = feather;
    s->round = 0;
    /* The frame is derived from the fields above, so they have to be in place
       before cgl_widget_init(): the tree walker reads `frame` and nothing else. */
    cgl_widget_init(&s->base, &shadow__vt, name, cgl_shadow_extent(s));
}

void cgl_shadow_set_caster(cgl_shadow_t *s, cgl_rect_t caster)
{
    if ((s == NULL) || blur__same_rect(s->caster, caster))
    {
        return;
    }
    s->caster = caster;
    shadow__regear(s);
}

void cgl_shadow_set(cgl_shadow_t *s, int16_t dx, int16_t dy, uint8_t spread, uint8_t feather)
{
    if ((s == NULL) || ((s->dx == dx) && (s->dy == dy) && (s->spread == spread) &&
                        (s->feather == feather)))
    {
        return;
    }
    s->dx = dx;
    s->dy = dy;
    s->spread = spread;
    s->feather = feather;
    shadow__regear(s);
}

void cgl_shadow_set_colors(cgl_shadow_t *s, cgl_color_t color, uint16_t alpha_q8)
{
    alpha_q8 = blur__alpha_q8(alpha_q8);
    if ((s == NULL) || ((s->color == color) && (s->alpha_q8 == alpha_q8)))
    {
        return;
    }
    s->color = color;
    s->alpha_q8 = alpha_q8;
    /* The shape did not move, so the frame is right and the frame is all that has
       to be repainted. */
    cgl_widget_invalidate(&s->base);
}

void cgl_shadow_set_round(cgl_shadow_t *s, int16_t radius)
{
    if ((s == NULL) || (s->round == radius) || ((radius <= 0) && (s->round == 0)))
    {
        return;
    }
    s->round = (radius > 0) ? radius : 0;
    shadow__regear(s);
}
