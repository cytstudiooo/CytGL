// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    app_page_flipclock.c
  * @brief   Split-flap clock page. See app_page_flipclock.h for the model, the
  *          switches and the honest statement about where the time comes from.
  *
  *  One `cos`, four faces
  *  ---------------------
  *  The whole animation is the single number `cgl_cos_q8(angle)` of the turning
  *  card, and the four faces a digit position owns are placed from it:
  *
  *      cos > 0 (0..90 deg)          cos < 0 (90..180 deg)
  *      --------------------         --------------------
  *      upper box:                   upper box:
  *        departing TOP, scale cos     arriving TOP, full (uncovered)
  *        (pinned at the hinge)      lower box:
  *      lower box:                     arriving BOTTOM, scale -cos
  *        departing BOTTOM, full       (pinned at the hinge) over
  *                                     departing BOTTOM
  *
  *  There is no `if (turning)` special case beyond that: at `cos == +256` the fold
  *  covers its whole half and the card is the departing digit, at `cos == -256` it
  *  covers the other half and the card is the arriving one, and the frame the turn
  *  is retired on is **pixel for pixel** the resting frame -- which is what lets
  *  `from = to` be assigned without a repaint that could flash.
  *
  *  The rows are walked in **destination** order with a Q16 accumulator that
  *  advances one source row per `256/scale` destination rows, so the face is a
  *  nearest-neighbour resample of the glyph and `scale == 256` is the identity
  *  (the step is exactly 65536 and every destination row lands on its own source
  *  row). The accumulator is what keeps a flipping digit from losing or doubling a
  *  row: the alternative -- computing the source row from the destination row with
  *  a division *per row* -- rounds both edges independently and leaves a one pixel
  *  seam where the fold meets what it covers.
  *
  *  Rasterising: this page writes through `cgl_canvas_row()` (like cgl_font.c), so
  *  it has to add the canvas pan itself and map through the warp if one is
  *  installed; both are done once per run of pixels by flipclock__run(). See the
  *  warning at the top of cgl_font.c for what forgetting the first one costs.
  ******************************************************************************
  */
#include "app_fx_config.h" /* APP_FX_FLIPCLOCK: whether this page exists at all */
#include "app_page_flipclock.h"

#include <cytgl/cytgl_config.h>
#include <cytgl/cgl_canvas.h>
#include <cytgl/cgl_font.h>
#include <cytgl/cgl_math.h>

#include "board_key.h" /* BOARD_KEY_LONG_MS: short press = flip, long press = back */

#if APP_FX_FLIPCLOCK

/* -------------------------------------------------------------------------- */
/* Palette                                                                    */
/* -------------------------------------------------------------------------- */

/** The wall: one vertical gradient, brighter at the top. */
#define COL_WALL_TOP CGL_RGB565(22, 25, 32)
#define COL_WALL_BOT CGL_RGB565(7, 8, 11)

/** The glow the digits sit in: a band of light centred on the card block, so the
    cards read as *lit* rather than as stickers on black. */
#define COL_GLOW CGL_RGB565(34, 41, 54)
#define FLIP_GLOW_R 54
#define FLIP_GLOW_MAX_Q8 96u

/** The panel's own bevelled edges -- the cheapest thing on the page and most of
    the work of "this is a device". */
#define COL_EDGE_TOP CGL_RGB565(48, 57, 74)
#define COL_EDGE_BOT CGL_RGB565(2, 2, 4)

/** The card: a dark face, its border, the lit edge toward the light and the shadow
    edge away from it. */
#define COL_CARD CGL_RGB565(34, 38, 47)
#define COL_CARD_EDGE CGL_RGB565(58, 64, 79)
#define COL_CARD_LIT CGL_RGB565(104, 114, 136)
#define COL_CARD_SHADOW CGL_RGB565(16, 18, 24)
#define COL_PIN CGL_RGB565(76, 84, 102)

/** The ink on the card, and what a card darkens *toward* as it turns edge-on. */
#define COL_INK CGL_RGB565(240, 244, 250)
#define COL_SHADE CGL_RGB565(6, 7, 10)

/** How dark a fully edge-on face gets, as a fraction of the way to COL_SHADE, Q8.
    ~74 %: the face is still traceable as it passes the hinge, which is what keeps
    the motion readable instead of the card vanishing for two frames. */
#define FLIP_SHADE_Q8 190u

/** The colon and the page's own texts. */
#define COL_COLON CGL_RGB565(255, 176, 32)
#define COL_DIM CGL_RGB565(122, 130, 146)
#define COL_TITLE CGL_RGB565(150, 160, 180)

/** The page's own text (title, mode, hint) -- the framework's 8x16, not the digit
    face: a face is ten digits and nothing else (see `FLIP_FACE` in the header). */
#define FLIP_TEXT_FONT (&cgl_font_8x16)

/* -------------------------------------------------------------------------- */
/* The turn: step -> angle -> cosine                                          */
/* -------------------------------------------------------------------------- */

uint16_t app_page_flipclock_turn_q8(uint8_t step)
{
    uint16_t lin;

    if (step >= (uint8_t)(FLIP_STEPS - 1u))
    {
        return 256u;
    }
    /* Stretched over FLIP_STEPS - 1 intervals: the last *drawn* step is the whole
       quarter turn, so the flip lands exactly on the arriving digit instead of a
       fraction of a row short of it (see the note in the header). */
    lin = (uint16_t)(((uint32_t)step << 8) / (uint32_t)(FLIP_STEPS - 1u));
    return cgl_anim_ease((cgl_ease_t)FLIP_EASE, lin);
}

uint8_t app_page_flipclock_turn_deg(uint8_t step)
{
    /* Whole degrees: 180 * p / 256 is an integer division on purpose -- the angle
       is what CGL_ANGLE_DEG() is fed, and a fraction of a degree would be thrown
       away there anyway. */
    return (uint8_t)(((uint32_t)app_page_flipclock_turn_q8(step) * 180u) >> 8);
}

int16_t app_page_flipclock_turn_cos(uint8_t step)
{
    return cgl_cos_q8(CGL_ANGLE_DEG(app_page_flipclock_turn_deg(step)));
}

/** The shade of a face at a given `|cos|`, Q8: 256 at face-on, FLIP_SHADE_Q8 at
    edge-on. Derived from the same cosine, so the darkening cannot drift from the
    projection that causes it. */
static uint16_t flipclock__shade(uint16_t scale_q8)
{
    uint32_t far_q8 = (uint32_t)(256u - scale_q8); /* how edge-on it is */

    return (uint16_t)(256u - ((far_q8 * FLIP_SHADE_Q8) >> 8));
}

/* -------------------------------------------------------------------------- */
/* Geometry                                                                   */
/* -------------------------------------------------------------------------- */

cgl_rect_t app_page_flipclock_cell_rect(uint8_t cell)
{
    return cgl_rect_wh(flip__cell_x(cell), FLIP_Y0, FLIP_CARD_W, FLIP_CARD_H);
}

cgl_rect_t app_page_flipclock_half_rect(uint8_t cell, uint8_t half)
{
    return cgl_rect_wh(flip__cell_x(cell), flip__half_y(half), FLIP_CARD_W, FLIP_HALF_H);
}

cgl_rect_t app_page_flipclock_colon_rect(uint8_t colon)
{
    return cgl_rect_wh((int16_t)(flip__colon_x(colon) + FLIP_COLON_GAP), FLIP_Y0, FLIP_COLON_W,
                       FLIP_CARD_H);
}

/* -------------------------------------------------------------------------- */
/* The rasteriser's per-band context                                          */
/* -------------------------------------------------------------------------- */

/**
 * Everything the face painter needs about *this* band: the clip and pan it has to
 * honour, whether a warp is installed, and which of the widget's rows this band can
 * receive at all.
 *
 * The last two fields are the whole point: a widget is drawn once per band, so a
 * painter that walks its 36 rows in every one of the 43 bands would do 43 times the
 * work -- `y0/y1` narrows the walk to the (at most `CGL_CFG_BAND_H`) rows this band
 * can show, and the Q16 accumulator is then *started* at that row rather than
 * walked up to it.
 */
typedef struct
{
    cgl_canvas_t *c;
    cgl_rect_t clip;     /**< screen coordinates                              */
    cgl_point_t pan;     /**< primitive -> screen (and, with a warp, source)  */
    bool warped;
    int16_t y0;          /**< first local row of the widget this band shows   */
    int16_t y1;          /**< last one (inclusive)                            */
} flip_paint_t;

static void flipclock__paint_begin(flip_paint_t *p, cgl_widget_t *w, cgl_canvas_t *c)
{
    cgl_rect_t clip = cgl_canvas_get_clip(c);
    int16_t band_lo = (int16_t)(c->origin_y - c->pan.y);
    int16_t band_hi = (int16_t)(c->origin_y + c->height - 1 - c->pan.y);

    p->c = c;
    p->clip = clip;
    p->pan = cgl_canvas_get_pan(c);
    p->warped = (cgl_canvas_get_warp(c) != NULL);

    /* The band, in local coordinates, intersected with the widget's own rows. */
    p->y0 = (int16_t)(clip.y0 - p->pan.y);
    p->y1 = (int16_t)(clip.y1 - p->pan.y);
    if (p->y0 < band_lo)
    {
        p->y0 = band_lo;
    }
    if (p->y1 > band_hi)
    {
        p->y1 = band_hi;
    }
    if (p->y0 < w->frame.y0)
    {
        p->y0 = w->frame.y0;
    }
    if (p->y1 > w->frame.y1)
    {
        p->y1 = w->frame.y1;
    }
}

/**
 * Write one horizontal run of `col` at local row `ly`, from local x0 to x1.
 *
 * This is the framework's own "one row of pixels" step (cgl_font.c does the same
 * thing inline), which is why the pan and the warp have to be applied here: the
 * primitives would do it for us, but a glyph face is a resample and cannot be
 * expressed as a rectangle.
 */
static void flipclock__run(const flip_paint_t *p, int16_t lx0, int16_t lx1, int16_t ly,
                           cgl_color_t col)
{
    int16_t py = (int16_t)(ly + p->pan.y);
    int16_t dy = p->warped ? cgl_canvas_map_y(p->c, py) : py;
    cgl_color_t *dst;

    if ((dy < p->clip.y0) || (dy > p->clip.y1))
    {
        return;
    }
    dst = cgl_canvas_row(p->c, dy);
    if (dst == NULL)
    {
        return;
    }
    if (lx0 > lx1)
    {
        return;
    }

    if (p->warped)
    {
        cgl_rect_t src_clip = cgl_canvas_get_src_clip(p->c);
        int16_t x;

        for (x = lx0; x <= lx1; x++)
        {
            int16_t px;

            if ((x < src_clip.x0) || (x > src_clip.x1))
            {
                continue; /* the source window, see cgl_canvas.h */
            }
            px = cgl_canvas_map_x(p->c, x, py);
            if ((px < p->clip.x0) || (px > p->clip.x1))
            {
                continue;
            }
            dst[px] = col;
        }
        return;
    }

    /* WARNING: `dst` is indexed by **screen** x, so the pan is added *before* the
       clip test and the write. Testing a local x against a screen space clip is the
       same class of mistake as forgetting the pan in cgl_font.c: it looks correct
       for ever on a page that is never translated, and then the digits slide out
       from under their own cards during a transition. */
    {
        int16_t sx0 = (int16_t)(lx0 + p->pan.x);
        int16_t sx1 = (int16_t)(lx1 + p->pan.x);

        if (sx0 < p->clip.x0)
        {
            sx0 = p->clip.x0;
        }
        if (sx1 > p->clip.x1)
        {
            sx1 = p->clip.x1;
        }
        for (; sx0 <= sx1; sx0++)
        {
            dst[sx0] = col;
        }
    }
}

/**
 * The same run, blended in at `alpha_q8` (256 = the hard run above): this is the
 * foreshortened glyph's coverage from the area average, and nothing else.
 *
 * WARNING: it reads the destination pixel, so it is only valid where something has
 * already been drawn -- which is the case here: every face fills its row with the
 * card's colour immediately before its glyph goes on top.
 */
static void flipclock__run_blend(const flip_paint_t *p, int16_t lx0, int16_t lx1, int16_t ly,
                                 cgl_color_t col, uint16_t alpha_q8)
{
    int16_t py = (int16_t)(ly + p->pan.y);
    int16_t dy = p->warped ? cgl_canvas_map_y(p->c, py) : py;
    cgl_color_t *dst;

    if (alpha_q8 >= CGL_CANVAS_INK_OPAQUE)
    {
        flipclock__run(p, lx0, lx1, ly, col);
        return;
    }
    if ((alpha_q8 == 0u) || ((dy < p->clip.y0) || (dy > p->clip.y1)))
    {
        return;
    }
    dst = cgl_canvas_row(p->c, dy);
    if ((dst == NULL) || (lx0 > lx1))
    {
        return;
    }

    if (p->warped)
    {
        cgl_rect_t src_clip = cgl_canvas_get_src_clip(p->c);
        int16_t x;

        for (x = lx0; x <= lx1; x++)
        {
            int16_t px;

            if ((x < src_clip.x0) || (x > src_clip.x1))
            {
                continue;
            }
            px = cgl_canvas_map_x(p->c, x, py);
            if ((px < p->clip.x0) || (px > p->clip.x1))
            {
                continue;
            }
            dst[px] = cgl_color_blend_q8(dst[px], col, alpha_q8);
        }
        return;
    }

    {
        int16_t x0 = (int16_t)(lx0 + p->pan.x);
        int16_t x1 = (int16_t)(lx1 + p->pan.x);

        if (x0 < p->clip.x0)
        {
            x0 = p->clip.x0;
        }
        if (x1 > p->clip.x1)
        {
            x1 = p->clip.x1;
        }
        for (; x0 <= x1; x0++)
        {
            dst[x0] = cgl_color_blend_q8(dst[x0], col, alpha_q8);
        }
    }
}

/* -------------------------------------------------------------------------- */
/* One half-piece of one digit                                                */
/* -------------------------------------------------------------------------- */

/** How wide a face may be before the column counters on the stack have to grow. */
#define FLIP_FACE_MAX_W 48u

_Static_assert(FLIP_FACE_W <= FLIP_FACE_MAX_W,
               "the digit face is wider than the painter's column counters: raise FLIP_FACE_MAX_W");

/**
 * Paint half of a digit: the card's face, then the glyph on it, foreshortened
 * vertically by `scale_q8` (256 = life size).
 *
 * The glyph is **always** drawn against the hinge (the box's inner edge) and the
 * card's padding is always at the outer edge: the digit's two halves meet at the
 * hinge, so a single padded row there would split the digit in the middle. The card
 * *fill* reaches further out than the glyph by that padding, foreshortened with it --
 * a real card's margin compresses along with the print on it.
 *
 * The foreshortening is an **area average**, not a nearest sample. At life size the
 * two are the same thing (one source row per destination row, and the code takes the
 * exact path below); the moment the fold turns, a destination row covers more than
 * one source row and the average of them is what keeps the turning digit's edges
 * smooth instead of stepping by a whole row. `cgl_color_blend_q8` does the blend, so
 * this page has no second blend formula.
 *
 * `face` and `ink` are passed in already shaded: the caller owns the darkening,
 * because the two faces of the fold are shaded from *their own* cosine while the
 * fixed leaves never darken at all.
 */
static void flipclock__paint_half(const flip_paint_t *p, uint8_t cell, uint8_t half,
                                  uint8_t digit, uint16_t scale_q8, cgl_color_t face,
                                  cgl_color_t ink)
{
    flip_digit_face_t f = flip__face();
    const uint8_t *glyph;
    cgl_rect_t box;
    uint8_t rows_src;
    uint16_t card_rows;
    uint16_t glyph_rows;
    int16_t origin;
    bool grow_up;
    int16_t d_lo;
    int16_t d_hi;
    int16_t gx0;
    uint16_t d;
    uint8_t counts[FLIP_FACE_MAX_W];

    if ((scale_q8 == 0u) || (digit > 9u) || (f.h < 2u))
    {
        return;
    }
    rows_src = (uint8_t)(f.h / 2u);
    glyph = f.data + ((uint32_t)(f.first + digit) * f.stride) +
            (((uint32_t)half * rows_src) * f.bpr);

    /* The card's half and the glyph's half, both measured from the hinge outward. */
    card_rows = (uint16_t)(((uint32_t)FLIP_HALF_H * scale_q8) >> 8);
    glyph_rows = (uint16_t)(((uint32_t)(rows_src * f.scale) * scale_q8) >> 8);
    if (card_rows == 0u)
    {
        return;
    }

    box = app_page_flipclock_half_rect(cell, half);
    /* The hinge of the upper box is its bottom edge and the hinge of the lower box is
       its top one -- so "which way the rows grow" is one comparison. */
    grow_up = (half == FLIP_HALF_TOP);
    origin = grow_up ? box.y1 : box.y0;

    /* Which rows this band can show, in "distance from the hinge" units. */
    if (grow_up)
    {
        d_lo = (int16_t)(origin - p->y1);
        d_hi = (int16_t)(origin - p->y0);
    }
    else
    {
        d_lo = (int16_t)(p->y0 - origin);
        d_hi = (int16_t)(p->y1 - origin);
    }
    if (d_lo < 0)
    {
        d_lo = 0;
    }
    if (d_hi > (int16_t)(card_rows - 1u))
    {
        d_hi = (int16_t)(card_rows - 1u);
    }
    if (d_lo > d_hi)
    {
        return; /* this band shows none of the face */
    }

    gx0 = (int16_t)(box.x0 + FLIP_PAD_X);

    for (d = (uint16_t)d_lo; d <= (uint16_t)d_hi; d++)
    {
        int16_t ly = (int16_t)(grow_up ? (origin - (int16_t)d) : (origin + (int16_t)d));

        /* The card's face for this row ... */
        flipclock__run(p, box.x0, box.x1, ly, face);

        /* ... and the glyph on it, over the source rows this destination row covers. */
        if (d < glyph_rows)
        {
            uint16_t s0 = (uint16_t)(((uint32_t)d * rows_src) / glyph_rows);
            uint16_t s1 = (uint16_t)((((uint32_t)d + 1u) * rows_src + glyph_rows - 1u) /
                                     glyph_rows);
            uint8_t g0;
            uint8_t g1;
            uint8_t k;
            uint8_t col;
            uint32_t base;

            if (s1 > rows_src)
            {
                s1 = rows_src;
            }
            /* Mirror into the glyph's own row order when the half grows upward. */
            g0 = (uint8_t)(grow_up ? (rows_src - s1) : s0);
            g1 = (uint8_t)(grow_up ? (rows_src - s0) : s1);
            k = (uint8_t)(g1 - g0);
            base = (uint32_t)g0 * f.bpr;

            if (k == 1u)
            {
                /* Life size (or the 12x24 face's own 3x): one source row, hard pixels,
                   which is what makes "the turn landed" and "never turned" identical. */
                const uint8_t *grow = glyph + base;

                for (col = 0u; col < f.w; col++)
                {
                    int16_t lx;

                    if (((grow[col >> 3] >> (col & 7u)) & 0x01u) == 0u)
                    {
                        continue;
                    }
                    lx = (int16_t)(gx0 + ((int16_t)col * (int16_t)f.scale));
                    flipclock__run(p, lx, (int16_t)(lx + f.scale - 1), ly, ink);
                }
            }
            else
            {
                /* Covered by more than one source row: count how many of them are lit
                   per column and blend the ink in at that coverage. */
                uint8_t r;

                for (col = 0u; col < f.w; col++)
                {
                    counts[col] = 0u;
                }
                for (r = g0; r < g1; r++)
                {
                    const uint8_t *grow = glyph + base + ((uint32_t)(r - g0) * f.bpr);

                    for (col = 0u; col < f.w; col++)
                    {
                        counts[col] = (uint8_t)(counts[col] +
                                                ((grow[col >> 3] >> (col & 7u)) & 0x01u));
                    }
                }
                for (col = 0u; col < f.w; col++)
                {
                    int16_t lx;

                    if (counts[col] == 0u)
                    {
                        continue;
                    }
                    lx = (int16_t)(gx0 + ((int16_t)col * (int16_t)f.scale));
                    flipclock__run_blend(p, lx, (int16_t)(lx + f.scale - 1), ly, ink,
                                         (uint16_t)(((uint32_t)counts[col] << 8) / k));
                }
            }
        }
    }
}

/**
 * The card's chrome: a one pixel border around each half, the lit edge facing the
 * light (up) and the shadow edge away from it, and the two hinge pins on the gap.
 *
 * Drawn **after** the faces on purpose: the faces are opaque and cover the whole
 * box as they turn, so a border drawn first would disappear the moment the card
 * moved. The glyph never reaches the border (FLIP_PAD_X of padding), so drawing it
 * on top costs no ink.
 */
static void flipclock__chrome(const flip_paint_t *p, uint8_t cell)
{
    cgl_rect_t top = app_page_flipclock_half_rect(cell, FLIP_HALF_TOP);
    cgl_rect_t bot = app_page_flipclock_half_rect(cell, FLIP_HALF_BOTTOM);
    int16_t gap_y = (int16_t)(top.y1 + 1);

    /* upper box: lit top, shadowed bottom (the hinge side) */
    flipclock__run(p, top.x0, top.x1, top.y0, COL_CARD_LIT);
    flipclock__run(p, top.x0, top.x1, top.y1, COL_CARD_SHADOW);
    flipclock__run(p, top.x0, top.x1, top.y0 + 1, COL_CARD_EDGE);
    /* lower box: shadowed top (the hinge side), lit bottom */
    flipclock__run(p, bot.x0, bot.x1, bot.y0, COL_CARD_SHADOW);
    flipclock__run(p, bot.x0, bot.x1, bot.y1, COL_CARD_LIT);
    flipclock__run(p, bot.x0, bot.x1, bot.y1 - 1, COL_CARD_EDGE);

    /* the two vertical borders, drawn over both halves at once. WARNING: only the
       rows this band can receive -- the widget is drawn once per band, so walking
       all 73 rows here would cost 19 times what it needs to in every one of the 19
       bands a card spans. */
    {
        int16_t y0 = (top.y0 > p->y0) ? top.y0 : p->y0;
        int16_t y1 = (bot.y1 < p->y1) ? bot.y1 : p->y1;
        int16_t y;

        for (y = y0; y <= y1; y++)
        {
            flipclock__run(p, top.x0, top.x0, y, COL_CARD_EDGE);
            flipclock__run(p, top.x1, top.x1, y, COL_CARD_EDGE);
        }
    }

    /* the hinge pins, straddling the gap */
    flipclock__run(p, top.x0, (int16_t)(top.x0 + 1), gap_y, COL_PIN);
    flipclock__run(p, (int16_t)(top.x1 - 1), top.x1, gap_y, COL_PIN);
    flipclock__run(p, top.x0, (int16_t)(top.x0 + 1), (int16_t)(gap_y + 1), COL_PIN);
    flipclock__run(p, (int16_t)(top.x1 - 1), top.x1, (int16_t)(gap_y + 1), COL_PIN);
}

/**
 * One digit position, at whatever point of its turn it is on.
 *
 * Draw order **is** the model: the two faces that stay put go down first (the
 * arriving top half behind the fold, the departing bottom half under it), then the
 * two faces of the turning card.
 */
static void flipclock__digit(const flip_paint_t *p, const app_page_flipclock_t *page, uint8_t cell)
{
    const flip_digit_t *d = &page->digit[cell];
    cgl_color_t face = COL_CARD;
    cgl_color_t ink = COL_INK;
    int16_t cos_q8;
    uint16_t s_pos;
    uint16_t s_neg;

    if (!d->turning)
    {
        /* At rest: two faces, and they are the same digit. */
        flipclock__paint_half(p, cell, FLIP_HALF_TOP, d->from, 256u, face, ink);
        flipclock__paint_half(p, cell, FLIP_HALF_BOTTOM, d->from, 256u, face, ink);
        flipclock__chrome(p, cell);
        return;
    }

    cos_q8 = app_page_flipclock_turn_cos(d->turn);
    s_pos = (cos_q8 > 0) ? (uint16_t)cos_q8 : 0u;          /* toward the viewer   */
    s_neg = (cos_q8 < 0) ? (uint16_t)(-cos_q8) : 0u;       /* past edge-on        */

    /* (1) the arriving digit's top half: the lower piece's BACK face, which the
           fold uncovers. Drawn at life size rather than at (256 - cos): the fold
           covers the rest of the box anyway, and the two would otherwise have to
           agree on their rounding to avoid a seam. */
    flipclock__paint_half(p, cell, FLIP_HALF_TOP, d->to, 256u, face, ink);

    /* (2) the departing digit's bottom half: the lower piece's FRONT face, which the
           fold lands on. Never scaled -- it is what the card covers. */
    flipclock__paint_half(p, cell, FLIP_HALF_BOTTOM, d->from, 256u, face, ink);

    /* (3) the fold's FRONT face: the departing digit's top half, folding toward the
           hinge and darkening as it turns edge-on. */
    if (s_pos != 0u)
    {
        uint16_t shade = flipclock__shade(s_pos);

        flipclock__paint_half(p, cell, FLIP_HALF_TOP, d->from, s_pos,
                              cgl_color_blend_q8(COL_SHADE, COL_CARD, shade),
                              cgl_color_blend_q8(COL_SHADE, COL_INK, shade));
    }

    /* (4) the fold's BACK face: the arriving digit's bottom half, landing from the
           hinge outward. */
    if (s_neg != 0u)
    {
        uint16_t shade = flipclock__shade(s_neg);

        flipclock__paint_half(p, cell, FLIP_HALF_BOTTOM, d->to, s_neg,
                              cgl_color_blend_q8(COL_SHADE, COL_CARD, shade),
                              cgl_color_blend_q8(COL_SHADE, COL_INK, shade));
    }

    flipclock__chrome(p, cell);
}

/** One colon: two square dots, aligned with the middle of each half. */
static void flipclock__colon(const flip_paint_t *p, uint8_t colon, bool on)
{
    cgl_rect_t r = app_page_flipclock_colon_rect(colon);
    int16_t cx = (int16_t)(r.x0 + (FLIP_COLON_W / 2));
    int16_t ys[FLIP_COLONS];
    uint8_t i;

    if (!on)
    {
        return; /* off means "not drawn": the wall shows through, which is the blink */
    }
    ys[0] = (int16_t)(FLIP_Y0 + (FLIP_HALF_H / 2));
    ys[1] = (int16_t)(FLIP_Y0 + FLIP_HALF_H + FLIP_CARD_GAP + (FLIP_HALF_H / 2));

    for (i = 0u; i < FLIP_COLONS; i++)
    {
        int16_t y0 = (int16_t)(ys[i] - (FLIP_DOT / 2));
        int16_t x0 = (int16_t)(cx - (FLIP_DOT / 2));
        int16_t y;

        for (y = y0; y < (int16_t)(y0 + FLIP_DOT); y++)
        {
            flipclock__run(p, x0, (int16_t)(x0 + FLIP_DOT - 1), y, COL_COLON);
        }
    }
}

/* -------------------------------------------------------------------------- */
/* The wall                                                                   */
/* -------------------------------------------------------------------------- */

static void flipclock__wall_draw(cgl_widget_t *w, cgl_canvas_t *c)
{
    flip_paint_t p;
    int16_t y;
    int16_t card_cy = (int16_t)(FLIP_Y0 + (FLIP_CARD_H / 2));

    flipclock__paint_begin(&p, w, c);

    for (y = p.y0; y <= p.y1; y++)
    {
        uint16_t t_q8 = (uint16_t)(((uint32_t)(uint16_t)y << 8) / (CGL_CFG_SCREEN_H - 1u));
        cgl_color_t col = cgl_color_blend_q8(COL_WALL_TOP, COL_WALL_BOT, t_q8);
        int16_t dy = (int16_t)((y > card_cy) ? (y - card_cy) : (card_cy - y));

        /* The light behind the digits: a linear falloff, one multiply per row, and
           the reason the cards do not look pasted on a black page. */
        if (dy < FLIP_GLOW_R)
        {
            uint16_t glow = (uint16_t)((((uint32_t)(FLIP_GLOW_R - dy) * FLIP_GLOW_MAX_Q8) /
                                        FLIP_GLOW_R));
            col = cgl_color_blend_q8(col, COL_GLOW, glow);
        }

        if (y == 0)
        {
            col = COL_EDGE_TOP; /* the panel's lit top row */
        }
        else if (y == (int16_t)(CGL_CFG_SCREEN_H - 1))
        {
            col = COL_EDGE_BOT;
        }
        flipclock__run(&p, w->frame.x0, w->frame.x1, y, col);
    }
}

static void flipclock__cards_draw(cgl_widget_t *w, cgl_canvas_t *c)
{
    app_page_flipclock_t *page = (app_page_flipclock_t *)w->user;
    flip_paint_t p;
    uint8_t i;

    if (page == NULL)
    {
        return;
    }
    flipclock__paint_begin(&p, w, c);

    for (i = 0u; i < FLIP_COLONS; i++)
    {
        flipclock__colon(&p, i, page->colon_on);
    }
    for (i = 0u; i < (uint8_t)FLIP_DIGITS; i++)
    {
        flipclock__digit(&p, page, i);
    }
}

static const cgl_widget_vt_t flipclock__wall_vt = {
    .type = "flipclock_wall",
    .draw = flipclock__wall_draw,
    .update = NULL,
    .event = NULL,
};

static const cgl_widget_vt_t flipclock__cards_vt = {
    .type = "flipclock_cards",
    .draw = flipclock__cards_draw,
    .update = NULL,
    .event = NULL,
};

/* -------------------------------------------------------------------------- */
/* The time base                                                              */
/* -------------------------------------------------------------------------- */

uint8_t app_page_flipclock_hour12(uint8_t h)
{
    uint8_t h12 = (uint8_t)(h % 12u);

    return (h12 == 0u) ? 12u : h12;
}

/** The reading `t0 + elapsed`, as seconds since midnight. */
static uint32_t flipclock__sod(const app_page_flipclock_t *p)
{
    uint32_t elapsed_s = (p->last_ms - p->t0_ms) / CGL_CLOCK_MS_PER_S;

    return (uint32_t)((((uint32_t)p->t0_h * 3600u) + ((uint32_t)p->t0_m * 60u) + p->t0_s +
                       elapsed_s) % 86400u);
}

static void flipclock__split(uint32_t sod, uint8_t *h, uint8_t *m, uint8_t *s)
{
    *h = (uint8_t)(sod / 3600u);
    *m = (uint8_t)((sod / 60u) % 60u);
    *s = (uint8_t)(sod % 60u);
}

void app_page_flipclock_now(const app_page_flipclock_t *p, uint8_t *h, uint8_t *m, uint8_t *s)
{
    uint32_t sod;

    if (p == NULL)
    {
        if (h != NULL)
        {
            *h = 0u;
        }
        if (m != NULL)
        {
            *m = 0u;
        }
        if (s != NULL)
        {
            *s = 0u;
        }
        return;
    }
    sod = flipclock__sod(p);
    if (h != NULL)
    {
        *h = (uint8_t)(sod / 3600u);
    }
    if (m != NULL)
    {
        *m = (uint8_t)((sod / 60u) % 60u);
    }
    if (s != NULL)
    {
        *s = (uint8_t)(sod % 60u);
    }
}

uint32_t app_page_flipclock_seconds_of_day(const app_page_flipclock_t *p)
{
    return (p == NULL) ? 0u : flipclock__sod(p);
}

/** What each of the six digits shows for a reading, in cell order. Also the page's
    one place that knows 12 hour mode exists. */
static void flipclock__targets(uint32_t sod, uint8_t *t)
{
    uint8_t h;
    uint8_t m;
    uint8_t s;

    flipclock__split(sod, &h, &m, &s);
#if FLIP_HOUR_MODE == FLIP_HOUR_12
    h = app_page_flipclock_hour12(h);
#endif
    t[0] = (uint8_t)(h / 10u);
    t[1] = (uint8_t)(h % 10u);
    t[2] = (uint8_t)(m / 10u);
    t[3] = (uint8_t)(m % 10u);
    t[4] = (uint8_t)(s / 10u);
    t[5] = (uint8_t)(s % 10u);
}

/** Put every digit at `t` with no animation (the first frame, and after a set). */
static void flipclock__prime(app_page_flipclock_t *p, const uint8_t *t)
{
    uint8_t i;

    for (i = 0u; i < (uint8_t)FLIP_DIGITS; i++)
    {
        p->digit[i].from = t[i];
        p->digit[i].to = t[i];
        p->digit[i].turn = FLIP_STEPS;
        p->digit[i].turning = false;
        p->drawn[i] = 0xFFu; /* "not drawn yet": the first frame repaints */
    }
}

/** Turn every digit from `from` to `to` in one go. */
static void flipclock__turn_all(app_page_flipclock_t *p, const uint8_t *from, const uint8_t *to)
{
    uint8_t i;

    for (i = 0u; i < (uint8_t)FLIP_DIGITS; i++)
    {
        p->digit[i].from = from[i];
        p->digit[i].to = to[i];
        p->digit[i].turn = 0u;
        p->digit[i].turning = true;
    }
}

void app_page_flipclock_flip_all(app_page_flipclock_t *p)
{
    uint8_t now_t[FLIP_DIGITS];
    uint8_t prev_t[FLIP_DIGITS];
    uint32_t sod;

    if (p == NULL)
    {
        return;
    }
    /* No "wait for the first frame" case: the anchor is the frame clock's origin, so
       `sod` is answerable before this page has ever been drawn (`last_ms` is then 0,
       which is the origin too). See app_page_flipclock.h. */
    sod = flipclock__sod(p);
    flipclock__targets(sod, now_t);
    flipclock__targets((sod + 86399u) % 86400u, prev_t);
    flipclock__turn_all(p, prev_t, now_t);
}

uint8_t app_page_flipclock_digit_at(const app_page_flipclock_t *p, uint8_t cell)
{
    if ((p == NULL) || (cell >= (uint8_t)FLIP_DIGITS))
    {
        return 0u;
    }
    return p->digit[cell].turning ? p->digit[cell].to : p->digit[cell].from;
}

uint8_t app_page_flipclock_digit_arriving(const app_page_flipclock_t *p, uint8_t cell)
{
    if ((p == NULL) || (cell >= (uint8_t)FLIP_DIGITS))
    {
        return 0u;
    }
    return p->digit[cell].to;
}

uint8_t app_page_flipclock_turn_step(const app_page_flipclock_t *p, uint8_t cell)
{
    if ((p == NULL) || (cell >= (uint8_t)FLIP_DIGITS))
    {
        return FLIP_STEPS;
    }
    return p->digit[cell].turn;
}

bool app_page_flipclock_turning(const app_page_flipclock_t *p, uint8_t cell)
{
    if ((p == NULL) || (cell >= (uint8_t)FLIP_DIGITS))
    {
        return false;
    }
    return p->digit[cell].turning;
}

uint32_t app_page_flipclock_frames(const app_page_flipclock_t *p)
{
    return (p == NULL) ? 0u : p->frames;
}

uint32_t app_page_flipclock_steps(const app_page_flipclock_t *p)
{
    return (p == NULL) ? 0u : p->steps;
}

void app_page_flipclock_set_time(app_page_flipclock_t *p, uint8_t h, uint8_t m, uint8_t s)
{
    if (p == NULL)
    {
        return;
    }
    p->set_pending = true;
    p->set_h = (uint8_t)(h % 24u);
    p->set_m = (uint8_t)(m % 60u);
    p->set_s = (uint8_t)(s % 60u);
}

/* -------------------------------------------------------------------------- */
/* Page lifecycle                                                             */
/* -------------------------------------------------------------------------- */

/** Put the mode label back in step with the hour mode and the reading. */
static void flipclock__refresh_mode(app_page_flipclock_t *p, uint8_t h)
{
#if FLIP_HOUR_MODE == FLIP_HOUR_12
    bool pm = (h >= 12u);

    if (pm != p->pm)
    {
        p->pm = pm;
        cgl_label_set_text(&p->mode, pm ? "12H PM" : "12H AM");
    }
#else
    (void)p;
    (void)h;
#endif
}

static void flipclock__create(cgl_page_t *page)
{
    app_page_flipclock_t *p = (app_page_flipclock_t *)page;
    cgl_rect_t screen = cgl_rect(0, 0, (int16_t)(CGL_CFG_SCREEN_W - 1),
                                 (int16_t)(CGL_CFG_SCREEN_H - 1));
    cgl_rect_t cards = cgl_rect_wh(0, (int16_t)(FLIP_Y0 - 6), CGL_CFG_SCREEN_W,
                                   (int16_t)(FLIP_CARD_H + 12));
    uint8_t i;

    /* --- the wall --------------------------------------------------------- */
    cgl_widget_init(&p->root, &flipclock__wall_vt, "flipclock.wall", screen);
    p->root.flags |= CGL_WF_CLIP;
    cgl_page_set_root(page, &p->root);

    /* --- the cards --------------------------------------------------------
     * One widget for all six digits and the two colons: they share the damage model
     * (a turning digit damages its own card), so splitting them per digit would buy
     * nothing but eight more `cgl_widget_t` in RAM.
     * -------------------------------------------------------------------- */
    cgl_widget_init(&p->cards, &flipclock__cards_vt, "flipclock.cards", cards);
    p->cards.user = p;
    p->cards.flags |= CGL_WF_CLIP;

    cgl_label_init(&p->title, "flipclock.title",
                   cgl_rect_wh(8, 8, 150, FLIP_TEXT_FONT->height), FLIP_TEXT_FONT, "FLIP CLOCK",
                   COL_TITLE, COL_WALL_TOP, false);

#if FLIP_HOUR_MODE == FLIP_HOUR_12
    cgl_label_init(&p->mode, "flipclock.mode", cgl_rect_wh(170, 8, 142, FLIP_TEXT_FONT->height),
                   FLIP_TEXT_FONT, "12H AM", COL_COLON, COL_WALL_TOP, false);
#else
    cgl_label_init(&p->mode, "flipclock.mode", cgl_rect_wh(170, 8, 142, FLIP_TEXT_FONT->height),
                   FLIP_TEXT_FONT, "24H", COL_COLON, COL_WALL_TOP, false);
#endif
    cgl_label_set_align(&p->mode, CGL_ALIGN_RIGHT);

    cgl_label_init(&p->hint, "flipclock.hint",
                   cgl_rect_wh(10, (int16_t)(FLIP_Y0 + FLIP_CARD_H + 14), 300,
                               FLIP_TEXT_FONT->height),
                   FLIP_TEXT_FONT, "TAP=FLIP  HOLD=BACK", COL_DIM, COL_WALL_BOT, false);
    cgl_label_set_align(&p->hint, CGL_ALIGN_CENTER);

    (void)cgl_widget_add_child(&p->root, &p->cards);
    (void)cgl_widget_add_child(&p->root, &p->title.base);
    (void)cgl_widget_add_child(&p->root, &p->mode.base);
    (void)cgl_widget_add_child(&p->root, &p->hint.base);

    /* Every digit starts at the configured reading and at rest; the first frame puts
       the time base's reading on the cards and (on an entrance) plays the flip. The
       **time base is not touched here**: this function runs again on every re-entry,
       and the reading has to keep running across that (see the warning on `t0_ms`). */
    for (i = 0u; i < (uint8_t)FLIP_DIGITS; i++)
    {
        p->digit[i].from = 0u;
        p->digit[i].to = 0u;
        p->digit[i].turn = FLIP_STEPS;
        p->digit[i].turning = false;
        p->drawn[i] = 0xFFu;
    }
    p->colon_on = true;
    p->pm = false;
    p->replay = false;
}

static void flipclock__enter(cgl_page_t *page, cgl_page_t *from, uint8_t kind)
{
    app_page_flipclock_t *p = (app_page_flipclock_t *)page;

    (void)from;
    (void)kind;

    /* Every entry replays the whole display as a flip: six cards turning at once is
       the one thing this page can do that a still frame cannot show. */
    p->replay = true;
    cgl_widget_invalidate(&p->root);
}

static void flipclock__step(cgl_page_t *page, uint32_t step_ms)
{
    app_page_flipclock_t *p = (app_page_flipclock_t *)page;
    uint8_t i;

    (void)step_ms;
    p->steps++;

    for (i = 0u; i < (uint8_t)FLIP_DIGITS; i++)
    {
        flip_digit_t *d = &p->digit[i];

        if (!d->turning)
        {
            continue;
        }
        d->turn++;
        if (d->turn >= FLIP_STEPS)
        {
            /* Landed: the card's back faces are the front ones now. The picture is
               the same as the frame before (turn_deg(FLIP_STEPS - 1) == 180), so
               this swap cannot flash. */
            d->turn = FLIP_STEPS;
            d->turning = false;
            d->from = d->to;
        }
    }
}

static void flipclock__frame(cgl_page_t *page, const cgl_clock_t *clk)
{
    app_page_flipclock_t *p = (app_page_flipclock_t *)page;
    uint8_t t[FLIP_DIGITS];
    uint8_t h;
    uint8_t m;
    uint8_t s;
    uint32_t sod;
    bool blink;
    uint8_t i;

    if (clk == NULL)
    {
        return; /* no clock, no time: there is nothing this page could draw */
    }
    p->frames++;
    p->last_ms = clk->now_ms;

    /* --- adopt a parked set ------------------------------------------------ */
    if (p->set_pending)
    {
        p->set_pending = false;
        p->t0_h = p->set_h;
        p->t0_m = p->set_m;
        p->t0_s = p->set_s;
        p->t0_ms = clk->now_ms;
    }

    sod = flipclock__sod(p);
    flipclock__split(sod, &h, &m, &s);
    flipclock__refresh_mode(p, h);

    /* --- the entrance (or a short press) ---------------------------------- */
    if (p->replay)
    {
        uint8_t prev[FLIP_DIGITS];

        p->replay = false;
        flipclock__targets((sod + 86399u) % 86400u, prev);
        flipclock__targets(sod, t);
        flipclock__prime(p, prev); /* so that a digit that did not change shows it */
        flipclock__turn_all(p, prev, t);
    }

    flipclock__targets(sod, t);

    /* --- edge detection: a digit whose value changed turns over ----------- */
    for (i = 0u; i < (uint8_t)FLIP_DIGITS; i++)
    {
        uint8_t shown = app_page_flipclock_digit_at(p, i);

        if (t[i] != shown)
        {
            p->digit[i].from = shown;
            p->digit[i].to = t[i];
            p->digit[i].turn = 0u;
            p->digit[i].turning = true;
        }
    }

    /* --- damage ------------------------------------------------------------
     * Only what moved: a cell whose turn step changed since the last frame, plus
     * the two colons when the blink flips. The damage model is one rectangle, so
     * a single turning digit repaints 19 bands and the whole block repaints 23 --
     * both far below the whole page.
     * -------------------------------------------------------------------- */
    for (i = 0u; i < (uint8_t)FLIP_DIGITS; i++)
    {
        if (p->digit[i].turn != p->drawn[i])
        {
            p->drawn[i] = p->digit[i].turn;
            cgl_widget_invalidate_rect(app_page_flipclock_cell_rect(i));
        }
    }

#if FLIP_COLON_BLINK
    blink = ((p->last_ms % CGL_CLOCK_MS_PER_S) < (CGL_CLOCK_MS_PER_S / 2u));
#else
    blink = true;
#endif
    if (blink != p->colon_on)
    {
        p->colon_on = blink;
        for (i = 0u; i < FLIP_COLONS; i++)
        {
            cgl_widget_invalidate_rect(app_page_flipclock_colon_rect(i));
        }
    }
}

static bool flipclock__event(cgl_page_t *page, const cgl_event_t *ev)
{
    app_page_flipclock_t *p = (app_page_flipclock_t *)page;

    switch (ev->kind)
    {
    case CGL_EV_KEY_UP:
        if (ev->hold_ms < BOARD_KEY_LONG_MS)
        {
            /* A short press turns all six: the page has no state to change, and
               this is the only way to see the whole display flip on demand. */
            app_page_flipclock_flip_all(p);
        }
        return true;

    case CGL_EV_KEY_DOWN:
    case CGL_EV_KEY_REPEAT:
        return true; /* eat them, so nothing leaks to a page below */

    default:
        /* KEY_LONG and BACK are deliberately not consumed: the navigator turns
           them into "pop the stack", which is how every page here is left. */
        return false;
    }
}

static const cgl_page_vt_t flipclock__page_vt = {
    .type = "page_flipclock",
    .on_create = flipclock__create,
    .on_destroy = NULL, /* every widget is a static member; nothing to free */
    .on_enter = flipclock__enter,
    .on_exit = NULL,
    .on_pause = NULL,
    .on_resume = NULL,
    .on_step = flipclock__step,
    .on_frame = flipclock__frame,
    .on_event = flipclock__event,
};

/* -------------------------------------------------------------------------- */
/* Public API                                                                 */
/* -------------------------------------------------------------------------- */

void app_page_flipclock_attach(cgl_page_t *page, const cgl_page_ctx_t *ctx)
{
    app_page_flipclock_t *p = (app_page_flipclock_t *)page;

    p->links = ((ctx != NULL) ? (app_links_t *)ctx->app : NULL);
    p->screen = ((ctx != NULL) ? ctx->screen : NULL);

    /* The anchor is the frame clock's **origin** (`now_ms` is "ms since
       cgl_clock_init", see cgl_time.h), i.e. power-on -- not this page's first frame.
       This runs once, from `cgl_page_register()`; `on_create` runs again on every
       re-entry (the navigator destroys the page it pops), so nothing that has to
       survive a re-entry may live there. */
    p->t0_ms = 0u;
    p->t0_h = (uint8_t)FLIP_START_H;
    p->t0_m = (uint8_t)FLIP_START_M;
    p->t0_s = (uint8_t)FLIP_START_S;
    p->set_pending = false;
    p->set_h = (uint8_t)FLIP_START_H;
    p->set_m = (uint8_t)FLIP_START_M;
    p->set_s = (uint8_t)FLIP_START_S;
    p->replay = false;
    p->last_ms = 0u;
    p->frames = 0u;
    p->steps = 0u;

    cgl_page_init(page, &flipclock__page_vt, "flipclock", (void *)ctx);

    /* COVER_UP / COVER_DOWN: only this page moves, so the page below stays put and
       the arrival reads as a panel being dropped over the menu. It is also the
       cheapest transition there is (no warp, so the flip frames are not resampled
       through the suction mapping while they run). */
    cgl_page_set_trans_enter(&p->base, CGL_TRANS_COVER_UP, CGL_EASE_OUT_CUBIC, 360u);
    cgl_page_set_trans_leave(&p->base, CGL_TRANS_COVER_DOWN, CGL_EASE_OUT_CUBIC, 360u);
}

#endif /* APP_FX_FLIPCLOCK */
