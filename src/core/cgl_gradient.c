// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_gradient.c
  * @brief   LCD UI framework - integer colour ramps (linear + radial).
  *
  *  See cgl_gradient.h for the model (Q8 positions, stop table, and why a
  *  vertical ramp is per row while a horizontal one is per pixel). What this
  *  file has to explain is the arithmetic.
  *
  *  Two ways of walking a ramp, and why
  *  -----------------------------------
  *  `cgl_math_frac_q8()` is the framework's shared value -> Q8 fraction and it
  *  is what the vertical ramp uses: it is exact to the last bit and it runs
  *  **once per row**, so its nine iterations are free there.
  *
  *  A horizontal ramp needs the same fraction **once per pixel**, and nine
  *  iterations per pixel is not free: a 100 px wide gradient costs 900
  *  iterations per band, 43 bands per frame. So the horizontal walk is
  *  incremental instead -- one Q24 step computed once per rectangle and then
  *  an add per pixel:
  *
  *      step_q24 = (2^24 + span/2) / span        span = width - 1
  *      t        = (acc + 2^15) >> 16            acc += step_q24
  *
  *  The bound on it: the step is rounded to at most 1/2 of a Q24 unit, so the
  *  accumulated error at the far edge is at most `span / 2^17` of a Q8 unit --
  *  under 1/256 for any span that fits on a panel this framework targets (it
  *  reaches 1 LSB at span = 512). Both ends are still exact: `acc = 0` at the
  *  near edge and the rounding of `t` lands on 256 at the far one.
  *
  *  The consequence worth knowing: a horizontal and a vertical ramp over the
  *  same two colours can differ by **one LSB per channel** at the same
  *  fraction. That is the same order as the truncation `cgl_color_lerp_q8()`
  *  already has, and it is why the difference is documented rather than fixed
  *  by making the vertical walk incremental too -- the vertical one is exact
  *  today and per-row work is not the cost that matters.
  *
  *  Banding, and why the ramp is dithered
  *  -------------------------------------
  *  An RGB565 panel has 32/64/32 levels per channel. A ramp that only spans a
  *  handful of them -- a dim backdrop is the usual case -- does not come out as
  *  a gradient but as a stack of flat bands: the demo sky (a 150 row vertical
  *  ramp) produces **18** distinct colours, one of which covers 18 consecutive
  *  rows. That is the horizontal striping the eye catches, and it is not an
  *  arithmetic bug: every one of those rows has the correct answer, there are
  *  simply not enough answers to go round.
  *
 *  The fix is to spend the sub-LSB remainder that `cgl_color_lerp_q8()`
 *  truncates away. Each channel is kept as a numerator in 1/256 of a level and
 *  truncated **plus a threshold** taken from a 4x4 threshold table indexed by the
 *  screen pixel, so a value between two levels becomes a mix of the two instead
 *  of one of them. Two properties make it cheap and safe:
 *
 *    - a value that is already exactly on a level is **untouched** (the
 *      threshold reaches at most 255/256 into the next one), so flat fills and
 *      both ends of a ramp stay bit-identical;
 *    - the threshold is a pure function of (screen x, screen y) and carries no
 *      state, which is the only shape a band renderer can use -- see
 *      `grad__phase_of()` for why error diffusion is not an option here.
 *
 *  Dithering alone is not enough, though, and the second half of the story is
 *  the table's *arrangement*. A vertical ramp holds one colour per row, so the
 *  four x-phases of a row are the four entries of one **matrix row**, and the
 *  row's average brightness is that row's mean. The usual choice, a 4x4 Bayer
 *  matrix, is column-balanced but **not** row-balanced (row means 88/152/104/168
 *  against an ideal 128), which leaves a 4-row sawtooth of +/-0.16 level on the
 *  row average -- visible as fine horizontal striping on a dim ramp, and
 *  invisible to every per-pixel and per-tile check because each of those rows is
 *  locally right. A horizontal ramp reads one matrix *column* per screen column
 *  instead, and Bayer's columns are all equal, which is why only the vertical
 *  ramps ever showed it. The table is therefore a **most-perfect magic square**:
 *  every row, column, diagonal and 2x2 block sums to the same value. See
 *  `cgl__dither4` for the numbers.
 *
 *  `CGL_CFG_GRADIENT_DITHER = 0` puts every threshold at 0, which is exactly
 *  the truncation this file had before: not a different rounding, the same one.
  *
  *  Warp
  *  ----
  *  Both shapes have a row-pointer fast path and a per-pixel path, and the
  *  per-pixel one is taken whenever a warp is installed: under a deformation
  *  there is no such thing as "a constant span of destination pixels", so a
  *  row pointer cannot be used at all. It costs more and it only runs during a
  *  page transition.
  ******************************************************************************
  */
#include <cytgl/cgl_gradient.h>

/* cgl_math_frac_q8() / cgl_math_isqrt() -- the shared fraction mapping and the
   integer square root. They arrive through cgl_gradient.h -> cgl_canvas.h ->
   cgl_math.h anyway, but this file names them directly, so it says so
   directly (same rule as cgl_bar.c). */
#include <cytgl/cgl_math.h>

/* -------------------------------------------------------------------------- */
/* dropped-stop counter (observable, same pattern as the widget counters)     */
/* -------------------------------------------------------------------------- */

static uint32_t s_stops_dropped = 0u;

uint32_t cgl_gradient_stops_dropped(void)
{
    return s_stops_dropped;
}

/* -------------------------------------------------------------------------- */
/* descriptor                                                                 */
/* -------------------------------------------------------------------------- */

void cgl_gradient_init(cgl_gradient_t *g, cgl_grad_dir_t dir)
{
    uint8_t i;

    if (g == NULL)
    {
        return;
    }
    g->dir = (uint8_t)dir;
    g->count = 0u;
    /* The stale entries are unreachable while count is 0, so this is not
       strictly needed -- but a ramp is usually built once and then read for
       the lifetime of the product, and a debugger showing a colour from a
       previous build costs more to diagnose than eight stores cost to run. */
    for (i = 0u; i < (uint8_t)CGL_CFG_GRADIENT_STOPS; i++)
    {
        g->stop[i].pos_q8 = 0u;
        g->stop[i].color = CGL_COLOR_BLACK;
    }
}

void cgl_gradient_set2(cgl_gradient_t *g, cgl_color_t a, cgl_color_t b)
{
    if (g == NULL)
    {
        return;
    }
    g->count = 2u;
    g->stop[0].pos_q8 = 0u;
    g->stop[0].color = a;
    g->stop[1].pos_q8 = 256u;
    g->stop[1].color = b;
}

bool cgl_gradient_add_stop(cgl_gradient_t *g, uint16_t pos_q8, cgl_color_t color)
{
    uint8_t at;

    if (g == NULL)
    {
        return false;
    }
    if (g->count >= (uint8_t)CGL_CFG_GRADIENT_STOPS)
    {
        s_stops_dropped++;
        return false;
    }
    if ((g->count > 0u) && (pos_q8 < g->stop[g->count - 1u].pos_q8))
    {
        /* Rejected and counted rather than "sorted into place": a table the
           caller thinks goes a->b->c and that really goes a->c->b draws a
           plausible ramp with two colours swapped, which is the kind of
           mistake a screenshot cannot settle. */
        s_stops_dropped++;
        return false;
    }

    /* Clamped rather than rejected: a position past the far edge is not
       ambiguous, it is just the far edge. It is still monotonic, so nothing
       about the table changes shape. */
    if (pos_q8 > 256u)
    {
        pos_q8 = 256u;
    }

    at = g->count;
    g->stop[at].pos_q8 = pos_q8;
    g->stop[at].color = color;
    g->count = (uint8_t)(at + 1u);
    return true;
}

void cgl_gradient_clear(cgl_gradient_t *g)
{
    if (g != NULL)
    {
        g->count = 0u;
    }
}

/* -------------------------------------------------------------------------- */
/* sampling: one definition of "the colour at t", at two precisions            */
/* -------------------------------------------------------------------------- */

/**
 * The segment `t_q8` falls in, as the two endpoint colours plus the Q8 fraction
 * of the way between them.
 *
 * Splitting the *search* away from the *interpolation* is what lets the
 * rasterisers ask for the un-rounded channel values (`grad__chan_num()`): the
 * ramp arithmetic then has exactly one definition, so a dithered fill cannot
 * disagree with `cgl_gradient_at()` about which two stops it is between -- the
 * same reason the blend formula itself lives in one place (see cgl_types.h).
 *
 * "One flat colour" (no stops, one stop, before the first, past the last) is
 * expressed by folding both endpoints onto that colour, which leaves one
 * interpolation path below instead of four early returns.
 */
static void grad__segment(const cgl_gradient_t *g, uint16_t t_q8,
                          cgl_color_t *ca, cgl_color_t *cb, uint16_t *f_q8)
{
    uint8_t i;
    uint8_t last;

    if ((g == NULL) || (g->count == 0u))
    {
        *ca = CGL_COLOR_BLACK;
        *cb = CGL_COLOR_BLACK;
        *f_q8 = 0u;
        return;
    }
    last = (uint8_t)(g->count - 1u);
    *ca = g->stop[0].color;
    *cb = g->stop[0].color;
    *f_q8 = 0u;
    if ((g->count == 1u) || (t_q8 <= g->stop[0].pos_q8))
    {
        return;
    }
    for (i = 1u; i <= last; i++)
    {
        uint16_t p0 = g->stop[i - 1u].pos_q8;
        uint16_t p1 = g->stop[i].pos_q8;
        uint16_t span = (uint16_t)(p1 - p0);
        uint16_t local;

        if (t_q8 > p1)
        {
            continue;
        }
        *ca = g->stop[i - 1u].color;
        *cb = g->stop[i].color;
        if (span == 0u)
        {
            /* Two stops on the same position: the segment has no length, so
               there is nothing to interpolate across. */
            *f_q8 = 256u;
            return;
        }
        local = (uint16_t)(t_q8 - p0);
        if (span == 256u)
        {
            /* What cgl_gradient_set2() produces, i.e. the common case: the
               local fraction *is* the position and there is no division. */
            *f_q8 = local;
        }
        else
        {
            *f_q8 = (uint16_t)(((uint32_t)local * 256u) / (uint32_t)span);
        }
        return;
    }
    /* Past the last stop: a ramp is sampled, never extrapolated. */
    *ca = g->stop[last].color;
    *cb = g->stop[last].color;
    *f_q8 = 0u;
}

/**
 * The three channels of `cgl_color_lerp_q8(a, b, f_q8)` **before** the `>>8`,
 * i.e. in 1/256 of one RGB565 level.
 *
 * Keeping the fraction is what makes dithering possible at all: the truncation
 * is the moment the information is destroyed, so it has to move out of the
 * interpolation and into `grad__pack()`, where a threshold can be added first.
 */
CGL_AINLINE void grad__chan_num(cgl_color_t a, cgl_color_t b, uint16_t f_q8,
                                uint32_t *nr, uint32_t *ng, uint32_t *nb)
{
    uint32_t inv = 256u - (uint32_t)f_q8;
    uint32_t f = (uint32_t)f_q8;

    *nr = (((uint32_t)((a >> 11) & 0x1Fu) * inv) + ((uint32_t)((b >> 11) & 0x1Fu) * f));
    *ng = (((uint32_t)((a >> 5) & 0x3Fu) * inv) + ((uint32_t)((b >> 5) & 0x3Fu) * f));
    *nb = (((uint32_t)(a & 0x1Fu) * inv) + ((uint32_t)(b & 0x1Fu) * f));
}

/** `t_q8` sampled into un-rounded channel numerators. */
static void grad__chan_of(const cgl_gradient_t *g, uint16_t t_q8,
                          uint32_t *nr, uint32_t *ng, uint32_t *nb)
{
    cgl_color_t a;
    cgl_color_t b;
    uint16_t f;

    grad__segment(g, t_q8, &a, &b, &f);
    grad__chan_num(a, b, f, nr, ng, nb);
}

/**
 * Truncate three channel numerators into RGB565, adding `d_q8` (1/256 of a
 * level) **before** the shift.
 *
 * No clamp is needed: a numerator is at most 31*256 (63*256 for green) and
 * `d_q8` is at most 255, so the sum never reaches the next level up.
 */
CGL_AINLINE cgl_color_t grad__pack(uint32_t nr, uint32_t ng, uint32_t nb, uint32_t d_q8)
{
    uint32_t r = (nr + d_q8) >> 8;
    uint32_t g = (ng + d_q8) >> 8;
    uint32_t b = (nb + d_q8) >> 8;

    return (cgl_color_t)((r << 11) | (g << 5) | b);
}

/** The colour at `t_q8`, dithered with `d_q8` (0 = plain truncation). */
static cgl_color_t grad__sample(const cgl_gradient_t *g, uint16_t t_q8, uint32_t d_q8)
{
    uint32_t nr;
    uint32_t ng;
    uint32_t nb;

    grad__chan_of(g, t_q8, &nr, &ng, &nb);
    return grad__pack(nr, ng, nb, d_q8);
}

cgl_color_t cgl_gradient_at(const cgl_gradient_t *g, uint16_t t_q8)
{
    /* d_q8 = 0 makes this bit-identical to the `cgl_color_lerp_q8()` it
       replaces: the threshold is added *before* the shift, so turning dithering
       off is not "a different rounding", it is the same one. */
    return grad__sample(g, t_q8, 0u);
}

/* -------------------------------------------------------------------------- */
/* helpers                                                                    */
/* -------------------------------------------------------------------------- */

/** True when the ramp is worth walking (2+ stops); otherwise it is one flat colour. */
static bool grad__is_ramp(const cgl_gradient_t *g)
{
    return (g != NULL) && (g->count >= 2u);
}

/* -------------------------------------------------------------------------- */
/* dither threshold                                                           */
/* -------------------------------------------------------------------------- */

#if CGL_CFG_GRADIENT_DITHER

/**
 * The 4x4 ordered-dither threshold table, scaled into 1/256 of one RGB565 level.
 *
 * It is a **most-perfect magic square** of order 4, not a Bayer matrix, and that
 * is the whole point of this comment. The sixteen entries are the uniform ladder
 * 8, 24, ... 248 -- `8 + 16k`, i.e. a Bayer matrix's ladder -- but arranged so
 * that **every row, every column, both diagonals and every 2x2 block (wrapping)
 * sums to 512**, which is 4 x the ideal 128.
 *
 * Why the arrangement matters, and why Bayer is the wrong one here. A vertical
 * ramp gives every pixel of a row the same colour, so the four x-phases of a row
 * are the four entries of **one matrix row**, and the row's average brightness is
 * therefore that matrix row's *mean*. The classic Bayer matrix is
 * column-balanced but not row-balanced -- its rows sum to 352 / 608 / 416 / 672,
 * means 88 / 152 / 104 / 168 against the ideal 128 -- so a vertical ramp comes
 * out with a 4-row sawtooth of +/-0.16 level laid on top of the ramp. On the
 * demo's dim sky that is the fine horizontal striping that survives the dither,
 * and it is not a quantisation artefact: it is this table's row means.
 *
 * The horizontal ramp is unaffected by the same matrix because it reads one
 * matrix **column** per screen column (its rows are constant, so the columns are
 * the constant-direction average), and Bayer's columns all sum to 512. That
 * asymmetry is exactly why the striping only ever showed on vertical ramps.
 *
 * A magic square cannot be a mid-way compromise either: making the rows equal
 * by giving every row the same threshold multiset would make the *row average*
 * advance in four 1/4-level steps per level, i.e. it would trade a 4-row
 * sawtooth for genuine flat bands. Balancing the 2x2 blocks as well is what
 * keeps the local density uniform while the rows and columns are equal, and it
 * is strictly better than Bayer even in that respect (Bayer's 2x2 sums range
 * over 416..608, this table's do not vary at all).
 *
 * The half-step is the same as before: the ladder is `8 + 16k` rather than
 * `16k` so that each threshold sits in the middle of its 1/16 band, which is
 * what keeps a *flat* fill flat -- `grad__pack()` adds the threshold before
 * truncating, and a value exactly on a level plus at most 255/256 still
 * truncates back onto it.
 *
 * 16 B of `static const`, i.e. flash -- which matters on the reference part,
 * where bss is 32720 of 32768. It sits inside the `#if` so that
 * `CGL_CFG_GRADIENT_DITHER = 0` removes the table together with the code that
 * reads it.
 */
static const uint8_t cgl__dither4[16] = {
       8, 120, 200, 184,
     216, 168,  24, 104,
      56,  72, 248, 136,
     232, 152,  40,  88
};

/** The threshold of one phase index (0..15). */
CGL_AINLINE uint32_t grad__thr(uint32_t phase)
{
    return (uint32_t)cgl__dither4[phase & 15u];
}

#else

/** Dithering off: the threshold is 0, which is the plain truncation. */
CGL_AINLINE uint32_t grad__thr(uint32_t phase)
{
    (void)phase;
    return 0u;
}

#endif /* CGL_CFG_GRADIENT_DITHER */

/**
 * The phase index of a **screen** pixel: which of the sixteen thresholds it gets.
 *
 * Screen coordinates, and not source coordinates and not band-relative ones, on
 * purpose. A band is CGL_CFG_BAND_H rows tall and the widget tree is repainted
 * for every one of them, so the pattern must be a pure function of where a pixel
 * ends up on the panel -- otherwise the same row would dither differently
 * depending on which band it happened to be drawn in, and repainting one band
 * would visibly change the texture of the rows next to it. This is also why the
 * dither is *ordered* and not error diffusion: anything that carries a remainder
 * forward from one row to the next is asking for state that a band renderer does
 * not have.
 */
CGL_AINLINE uint32_t grad__phase_of(int16_t sx, int16_t sy)
{
    return (uint32_t)((((uint16_t)sy & 3u) << 2) | ((uint16_t)sx & 3u));
}

/**
 * The Q24 step of the incremental horizontal walk (see the file comment).
 * `span` is `width - 1` and must be >= 1.
 */
static uint32_t grad__step_q24(uint32_t span)
{
    return (16777216u + (span >> 1u)) / span;
}

/** Q24 accumulator -> Q8 position, rounded, clamped to the far edge. */
static uint16_t grad__t_of_acc(uint32_t acc)
{
    uint32_t t = (acc + 32768u) >> 16;
    return (t > 256u) ? 256u : (uint16_t)t;
}

/**
 * Horizontal clip of a row-pointer walk: the intersection of [xs0, xs1]
 * (already in *screen* coordinates) with the clip window and with the row
 * itself. Returns false when nothing is left.
 *
 * Why the row clamp is here and not in `cgl_canvas_row()`: that function is
 * documented as returning an **unclipped** row, so the caller owns the
 * horizontal bound -- the same contract every row-pointer rasteriser in the
 * framework (cgl_font.c, cgl_canvas_blit) already honours.
 */
static bool grad__clamp_x(const cgl_canvas_t *c, int16_t *xs0, int16_t *xs1)
{
    int16_t limit = (int16_t)(c->width - 1);

    if (*xs0 < c->clip.x0)
    {
        *xs0 = c->clip.x0;
    }
    if (*xs1 > c->clip.x1)
    {
        *xs1 = c->clip.x1;
    }
    if (*xs1 > limit)
    {
        *xs1 = limit;
    }
    return (*xs0 <= *xs1);
}

/* -------------------------------------------------------------------------- */
/* rectangle                                                                  */
/* -------------------------------------------------------------------------- */

/** Vertical ramp: one colour per row, drawn through the ordinary span path. */
static void grad__rect_v(cgl_canvas_t *c, cgl_rect_t r, const cgl_gradient_t *g)
{
    int16_t y;

    for (y = r.y0; y <= r.y1; y++)
    {
        /* cgl_math_frac_q8() is the framework's shared mapping and it answers
           the degenerate case itself (y1 == y0 -> 0), so a one row tall
           rectangle draws the near colour rather than dividing by zero. */
        cgl_canvas_hline(c, r.x0, r.x1, y,
                         cgl_gradient_at(g, cgl_math_frac_q8(y, r.y0, r.y1)));
    }
}

/** Horizontal ramp, per-pixel, warp-correct (the only public door that maps a point). */
static void grad__rect_h_px(cgl_canvas_t *c, cgl_rect_t r, const cgl_gradient_t *g)
{
    int16_t x;
    int16_t y;

    for (y = r.y0; y <= r.y1; y++)
    {
        for (x = r.x0; x <= r.x1; x++)
        {
            /* Source coordinates for the phase: under a deformation the
               destination column of a pixel is not cheaply available here, and
               the pattern is transient anyway. What has to hold is only that it
               is a pure function of (x, y), so that it is stable across bands. */
            cgl_canvas_pixel(c, x, y,
                             grad__sample(g, cgl_math_frac_q8(x, r.x0, r.x1),
                                          grad__thr(grad__phase_of(x, y))));
        }
    }
}

/** Horizontal ramp, row-pointer path (no warp). */
static void grad__rect_h_rows(cgl_canvas_t *c, cgl_rect_t r, const cgl_gradient_t *g)
{
    cgl_point_t pan = cgl_canvas_get_pan(c);
    uint32_t span = (uint32_t)(r.x1 - r.x0);
    uint32_t step;
    int16_t y;

    if (span == 0u)
    {
        /* One column wide: there is no ramp to walk. cgl_math_frac_q8() would
           answer 0 for it too, so the near colour is the consistent answer. */
        for (y = r.y0; y <= r.y1; y++)
        {
            cgl_canvas_hline(c, r.x0, r.x1, y, cgl_gradient_at(g, 0u));
        }
        return;
    }
    step = grad__step_q24(span);

    for (y = r.y0; y <= r.y1; y++)
    {
        int16_t sy = (int16_t)(y + pan.y);
        int16_t xs0 = (int16_t)(r.x0 + pan.x);
        int16_t xs1 = (int16_t)(r.x1 + pan.x);
        int16_t sx;
        cgl_color_t *row;
        uint32_t acc = 0u;
        uint32_t prow;

        if ((sy < c->clip.y0) || (sy > c->clip.y1))
        {
            continue;
        }
        row = cgl_canvas_row(c, sy);
        if (row == NULL)
        {
            continue;
        }
        if (!grad__clamp_x(c, &xs0, &xs1))
        {
            continue;
        }
        /* The first pixel of the walk is not necessarily r.x0 (the clip window
           may have cut it off), so the accumulator starts where the walk does. */
        acc = (uint32_t)((int32_t)xs0 - (int32_t)(r.x0 + pan.x)) * step;
        prow = (uint32_t)(((uint16_t)sy & 3u) << 2);
        for (sx = xs0; sx <= xs1; sx++)
        {
            row[sx] = grad__sample(g, grad__t_of_acc(acc),
                                   grad__thr(prow | ((uint16_t)sx & 3u)));
            acc += step;
        }
    }
}

#if CGL_CFG_GRADIENT_DITHER
/**
 * Vertical ramp, dithered, row-pointer path.
 *
 * Every pixel of a row shares one ramp position, so the ramp is sampled **once
 * per row** and the row is then written from four pre-packed colours -- one per
 * x phase of the matrix, the y phase being fixed for the row. That keeps the
 * walk at one load and one store per pixel, which is what the
 * `cgl_canvas_hline()` it replaces cost, while still varying the threshold along
 * x.
 *
 * Varying it along y alone is not an option: it would trade an 18-row flat band
 * for a 4-row one, and the visible thing is the band, not its height. The two
 * axes of an ordered dither are not interchangeable -- x carries four different
 * thresholds *within* a row, which is what turns a hard step into a mix of the
 * two levels the value sits between.
 *
 * Because this is the only caller that reads a whole matrix **row** at a time,
 * it is also the only one that can see whether the table's rows are balanced:
 * `phase[]` is that row, and `row[sx] = phase[sx & 3]` makes the row average
 * exactly `sum(that row) / 4`. That is why the table is a magic square rather
 * than a Bayer matrix -- see `cgl__dither4`.
 */
static void grad__rect_v_dither(cgl_canvas_t *c, cgl_rect_t r, const cgl_gradient_t *g)
{
    cgl_point_t pan = cgl_canvas_get_pan(c);
    int16_t y;

    for (y = r.y0; y <= r.y1; y++)
    {
        int16_t sy = (int16_t)(y + pan.y);
        int16_t xs0 = (int16_t)(r.x0 + pan.x);
        int16_t xs1 = (int16_t)(r.x1 + pan.x);
        int16_t sx;
        cgl_color_t *row;
        cgl_color_t phase[4];
        uint32_t nr;
        uint32_t ng;
        uint32_t nb;
        uint32_t prow;
        int i;

        if ((sy < c->clip.y0) || (sy > c->clip.y1))
        {
            continue;
        }
        row = cgl_canvas_row(c, sy);
        if (row == NULL)
        {
            continue;
        }
        if (!grad__clamp_x(c, &xs0, &xs1))
        {
            continue;
        }
        grad__chan_of(g, cgl_math_frac_q8(y, r.y0, r.y1), &nr, &ng, &nb);
        prow = (uint32_t)(((uint16_t)sy & 3u) << 2);
        for (i = 0; i < 4; i++)
        {
            phase[i] = grad__pack(nr, ng, nb, grad__thr(prow | (uint32_t)i));
        }
        for (sx = xs0; sx <= xs1; sx++)
        {
            row[sx] = phase[((uint16_t)sx & 3u)];
        }
    }
}
#endif /* CGL_CFG_GRADIENT_DITHER */

static void grad__rect(cgl_canvas_t *c, cgl_rect_t r, const cgl_gradient_t *g)
{
    if (cgl_rect_is_empty(r))
    {
        return;
    }
    if (g->dir == (uint8_t)CGL_GRAD_V)
    {
#if CGL_CFG_GRADIENT_DITHER
        if (cgl_canvas_get_warp(c) == NULL)
        {
            /* The dithered walk writes through a row pointer, so it cannot be
               used under a deformation. There the flat `hline` path still runs
               (it is warp-correct because the column mapping is affine in x --
               see cgl_canvas.h -- so the two endpoints of the span are enough),
               undithered: a transition is moving, and bands are not what the eye
               is on while it moves. */
            grad__rect_v_dither(c, r, g);
            return;
        }
#endif
        grad__rect_v(c, r, g);
    }
    else if (cgl_canvas_get_warp(c) != NULL)
    {
        grad__rect_h_px(c, r, g);
    }
    else
    {
        grad__rect_h_rows(c, r, g);
    }
}

/* -------------------------------------------------------------------------- */
/* disc                                                                       */
/* -------------------------------------------------------------------------- */

/**
 * Distance from the centre as a Q8 fraction of the radius.
 *
 * `cgl_math_isqrt()` is the framework's integer square root (branchless, see
 * cgl_math.c) and it is called once per pixel -- a radial ramp genuinely needs
 * a distance per pixel, so unlike the horizontal linear walk there is nothing
 * to accumulate. That is the documented cost of this primitive: a disc of
 * radius R costs ~pi*R^2 square roots, and only the rows of the current band
 * are ever walked.
 */
static uint16_t grad__radial_t(uint32_t d2, int16_t radius)
{
    uint32_t d = cgl_math_isqrt(d2);
    uint32_t t = (d * 256u) / (uint32_t)radius;

    return (t > 256u) ? 256u : (uint16_t)t;
}

static void grad__disc_px(cgl_canvas_t *c, int16_t cx, int16_t cy, int16_t radius,
                          const cgl_gradient_t *g)
{
    int32_t r2 = (int32_t)radius * (int32_t)radius;
    int16_t dy;
    int16_t dx;

    for (dy = (int16_t)(-radius); dy <= radius; dy++)
    {
        for (dx = (int16_t)(-radius); dx <= radius; dx++)
        {
            int32_t d2 = ((int32_t)dx * (int32_t)dx) + ((int32_t)dy * (int32_t)dy);

            if (d2 > r2)
            {
                continue;
            }
            cgl_canvas_pixel(c, (int16_t)(cx + dx), (int16_t)(cy + dy),
                             grad__sample(g, grad__radial_t((uint32_t)d2, radius),
                                          grad__thr(grad__phase_of((int16_t)(cx + dx),
                                                                   (int16_t)(cy + dy)))));
        }
    }
}

static void grad__disc_rows(cgl_canvas_t *c, int16_t cx, int16_t cy, int16_t radius,
                            const cgl_gradient_t *g)
{
    cgl_point_t pan = cgl_canvas_get_pan(c);
    int32_t r2 = (int32_t)radius * (int32_t)radius;
    int16_t dy;

    for (dy = (int16_t)(-radius); dy <= radius; dy++)
    {
        int32_t dy2 = (int32_t)dy * (int32_t)dy;
        int16_t sy = (int16_t)(cy + dy + pan.y);
        int16_t hw;
        int16_t xs0;
        int16_t xs1;
        int16_t sx;
        cgl_color_t *row;

        if (dy2 > r2)
        {
            continue;
        }
        if ((sy < c->clip.y0) || (sy > c->clip.y1))
        {
            continue;
        }
        row = cgl_canvas_row(c, sy);
        if (row == NULL)
        {
            continue;
        }
        /* Half width of the disc on this row: the rest of the row cannot be
           touched by the shape at all, so it is not walked. */
        hw = (int16_t)cgl_math_isqrt((uint32_t)(r2 - dy2));
        xs0 = (int16_t)(cx - hw + pan.x);
        xs1 = (int16_t)(cx + hw + pan.x);
        if (!grad__clamp_x(c, &xs0, &xs1))
        {
            continue;
        }
        for (sx = xs0; sx <= xs1; sx++)
        {
            int32_t lx = (int32_t)sx - (int32_t)pan.x - (int32_t)cx;
            uint32_t d2 = (uint32_t)(((int32_t)lx * (int32_t)lx) + dy2);

            row[sx] = grad__sample(g, grad__radial_t(d2, radius),
                                   grad__thr(grad__phase_of(sx, sy)));
        }
    }
}

static void grad__disc(cgl_canvas_t *c, int16_t cx, int16_t cy, int16_t radius,
                       const cgl_gradient_t *g)
{
    if (radius <= 0)
    {
        /* The degenerate disc is a point, not an error (same rule as
           cgl_canvas_disc()): one pixel in the centre colour. */
        cgl_canvas_pixel(c, cx, cy, cgl_gradient_at(g, 0u));
        return;
    }
    if (cgl_canvas_get_warp(c) != NULL)
    {
        grad__disc_px(c, cx, cy, radius, g);
    }
    else
    {
        grad__disc_rows(c, cx, cy, radius, g);
    }
}

/* -------------------------------------------------------------------------- */
/* API                                                                        */
/* -------------------------------------------------------------------------- */

void cgl_canvas_fill_rect_gradient(cgl_canvas_t *c, cgl_rect_t r,
                                   cgl_color_t a, cgl_color_t b,
                                   cgl_grad_dir_t dir)
{
    cgl_gradient_t g;

    if (c == NULL)
    {
        return;
    }
    /* Built on the stack with the two-stop helper rather than spelling the
       table out again: `cgl_gradient_set2()` is also what makes the division
       free inside the walk, so "the fast path" is one code path, not two. */
    cgl_gradient_init(&g, dir);
    cgl_gradient_set2(&g, a, b);
    grad__rect(c, r, &g);
}

void cgl_canvas_fill_rect_gradient_stops(cgl_canvas_t *c, cgl_rect_t r,
                                         const cgl_gradient_t *g)
{
    if ((c == NULL) || !grad__is_ramp(g))
    {
        return;
    }
    grad__rect(c, r, g);
}

void cgl_canvas_disc_gradient(cgl_canvas_t *c, int16_t cx, int16_t cy,
                              int16_t radius, cgl_color_t inner, cgl_color_t outer)
{
    cgl_gradient_t g;

    if (c == NULL)
    {
        return;
    }
    /* A radial ramp is walked by distance, so the direction field is not
       consulted -- it is set anyway so that a descriptor inspected in a
       debugger never reads as uninitialised. */
    cgl_gradient_init(&g, CGL_GRAD_H);
    cgl_gradient_set2(&g, inner, outer);
    grad__disc(c, cx, cy, radius, &g);
}

void cgl_canvas_disc_gradient_stops(cgl_canvas_t *c, int16_t cx, int16_t cy,
                                    int16_t radius, const cgl_gradient_t *g)
{
    if ((c == NULL) || !grad__is_ramp(g))
    {
        return;
    }
    grad__disc(c, cx, cy, radius, g);
}
