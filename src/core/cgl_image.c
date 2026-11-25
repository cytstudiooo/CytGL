// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_image.c
  * @brief   LCD UI framework - image rasteriser and the image / sprite widgets.
  *
  *  The rasteriser walks its own shape row by row and writes straight into the
  *  band row returned by `cgl_canvas_row()`, which is what makes an image cost
  *  one store per drawn pixel instead of one **function call** per pixel. That is
  *  the same shape as `cgl_font.c`, and it carries the same two obligations,
  *  both of which were once measured bugs elsewhere in this tree:
  *
  *    1. `cgl_canvas_row()` wants a **screen row**, while the entry point is
  *       given **primitive** coordinates, so this file adds the canvas pan
  *       itself. Forgetting it makes the picture stay put while the rectangles
  *       around it move (see the note at the top of cgl_font.c).
  *
  *    2. With a warp installed the walk has to go **by source row** and map to
  *       the destination, because the column mapping depends on the row.
  *
  *  Neither the pan nor the clip is "handled" here: this file reproduces exactly
  *  the coordinate system `cgl_canvas_blit()` and `cgl_font.c` use, because a
  *  second interpretation of it would be the one nobody would find.
  ******************************************************************************
  */
#include <cytgl/cgl_image.h>

/* The same "one third of the way into the background" that cgl_button.c,
   cgl_toggle.c and cgl_icon.c use, so a disabled image sitting next to a
   disabled button does not read as a different kind of off. */
#define IMAGE__DISABLED_MIX 96u

static uint32_t s_image_rejected;
static uint32_t s_sprite_rejected;

uint32_t cgl_image_rejected(void)
{
    return s_image_rejected;
}

uint32_t cgl_sprite_rejected(void)
{
    return s_sprite_rejected;
}

/* -------------------------------------------------------------------------- */
/* geometry                                                                    */
/* -------------------------------------------------------------------------- */

int16_t cgl_img_w(const cgl_img_t *img, uint8_t scale)
{
    if ((img == NULL) || (scale == 0u))
    {
        return 0;
    }
    return (int16_t)((int32_t)img->w * (int32_t)scale);
}

int16_t cgl_img_h(const cgl_img_t *img, uint8_t scale)
{
    if ((img == NULL) || (scale == 0u))
    {
        return 0;
    }
    return (int16_t)((int32_t)img->h * (int32_t)scale);
}

/** Bytes one source pixel occupies, or 0 for MASK1 (which is bit packed). */
static uint16_t img__bpp(uint8_t fmt)
{
    switch (fmt)
    {
    case CGL_IMG_RGB565:
        return 2u;
    case CGL_IMG_COV8:
    case CGL_IMG_PAL8:
        return 1u;
    default:
        return 0u;
    }
}

/** Is this a format the rasteriser knows how to walk? */
static bool img__fmt_ok(uint8_t fmt)
{
    return (fmt == CGL_IMG_RGB565) || (fmt == CGL_IMG_COV8) ||
           (fmt == CGL_IMG_PAL8) || (fmt == CGL_IMG_MASK1);
}

/** The descriptor is coherent: something to read, a known format, and a palette
    where the format needs one. Checked once per draw, not per pixel. */
static bool img__ok(const cgl_img_t *img)
{
    if ((img == NULL) || (img->data == NULL) || (img->w == 0u) || (img->h == 0u))
    {
        return false;
    }
    if (!img__fmt_ok(img->fmt))
    {
        return false;
    }
    if ((img->fmt == CGL_IMG_PAL8) && (img->pal == NULL))
    {
        return false;
    }
    return true;
}

bool cgl_img_sub(const cgl_img_t *src, cgl_rect_t r, cgl_img_t *out)
{
    int32_t x0;
    int32_t y0;
    int32_t x1;
    int32_t y1;
    uint16_t bpp;
    uint16_t row_bytes;

    if ((src == NULL) || (out == NULL) || !img__ok(src) || cgl_rect_is_empty(r))
    {
        s_image_rejected++;
        return false;
    }

    /* Clamped, not refused: a cell that runs off the end of a strip is an
       authoring mistake, and "draw the part that exists" beats a wild read. */
    x0 = (r.x0 < 0) ? 0 : r.x0;
    y0 = (r.y0 < 0) ? 0 : r.y0;
    x1 = (r.x1 > (int32_t)src->w - 1) ? (int32_t)src->w - 1 : r.x1;
    y1 = (r.y1 > (int32_t)src->h - 1) ? (int32_t)src->h - 1 : r.y1;
    if ((x0 > x1) || (y0 > y1))
    {
        s_image_rejected++; /* entirely outside: nothing to view */
        return false;
    }

    /* A view whose left edge is **not** on a byte boundary cannot be expressed in
       MASK1 at all: the bit order has no sub-byte offset, so a sprite starting
       half a byte late would need the whole table shifted into RAM. Refused and
       counted, because the alternative -- quietly starting at the byte below --
       would be a sprite nobody can find. The other three formats are byte
       addressed and have no such restriction. */
    if ((src->fmt == CGL_IMG_MASK1) && ((x0 & 7) != 0))
    {
        s_image_rejected++;
        return false;
    }

    out->w = (uint16_t)(x1 - x0 + 1);
    out->h = (uint16_t)(y1 - y0 + 1);
    out->stride = src->stride; /* the row spacing does not change with the window */
    out->fmt = src->fmt;
    out->n_pal = src->n_pal;
    out->has_key = src->has_key;
    out->key = src->key;
    out->pal = src->pal;

    if (src->fmt == CGL_IMG_MASK1)
    {
        row_bytes = (uint16_t)((src->stride + 7u) / 8u);
        out->data = src->data + (((uint32_t)y0 * row_bytes) + ((uint32_t)x0 / 8u));
        out->bytes = (uint16_t)((uint32_t)row_bytes * out->h);
    }
    else
    {
        bpp = img__bpp(src->fmt);
        out->data = src->data + (((uint32_t)y0 * src->stride) + (uint32_t)x0) * bpp;
        out->bytes = (uint16_t)((uint32_t)bpp * src->stride * out->h);
    }
    return true;
}

/* -------------------------------------------------------------------------- */
/* the rasteriser                                                              */
/* -------------------------------------------------------------------------- */

/**
 * Write `n` **destination** pixels of one source row.
 *
 * @param dst     the first destination pixel of the range (the caller has already
 *                applied the clip / warp mapping, so this is a flat write)
 * @param line    the first byte of this source row
 * @param src_col the source column the **first** destination pixel covers. This is
 *                not always 0: the caller trims the column range to the clip
 *                window, and a trimmed range that starts at destination column
 *                37 starts at source column 37/scale. Passing 0 unconditionally
 *                is the bug that makes a clipped image show its left edge.
 * @param n       destination columns to write, which is `w * scale` for the
 *                untrimmed case and 1 for the per-pixel warp path
 *
 * Destination column `i` covers source column `src_col + i / scale`, walked with
 * an accumulator rather than a division -- the same "add the step, subtract on
 * carry" shape as the canvas's own pan mapping. Four inner loops, one per format,
 * because the statement inside the loop is what differs and a `switch` per pixel
 * would cost a branch per pixel to choose between them.
 *
 * The `COV8` blend goes through `cgl_color_blend_q8()`, the framework's only
 * blend formula (cgl_types.h), so a tinted sprite and a translucent rectangle
 * cannot compute different results for the same numbers. The warning that
 * `cgl_blur` and `cgl_emitter` have each been bitten by applies here too: a
 * packed RGB565 word must never be averaged as an integer.
 */
static void img__row(cgl_color_t *dst, const uint8_t *line, int16_t src_col, int16_t n,
                     const cgl_img_t *img, uint8_t scale, cgl_color_t ink, uint16_t ink_a)
{
    const int16_t sc = (int16_t)scale;
    int16_t sx = src_col;
    int16_t rem = 0;
    int16_t col;

    switch (img->fmt)
    {
    case CGL_IMG_RGB565:
        if (img->has_key != 0u)
        {
            const cgl_color_t key = img->key;
            for (col = 0; col < n; col++)
            {
                const cgl_color_t v =
                    (cgl_color_t)(((uint32_t)line[(uint32_t)sx * 2u] << 8) |
                                  line[((uint32_t)sx * 2u) + 1u]);
                if (v != key)
                {
                    dst[col] = v;
                }
                if (++rem >= sc)
                {
                    rem = 0;
                    sx++;
                }
            }
        }
        else
        {
            for (col = 0; col < n; col++)
            {
                dst[col] = (cgl_color_t)(((uint32_t)line[(uint32_t)sx * 2u] << 8) |
                                         line[((uint32_t)sx * 2u) + 1u]);
                if (++rem >= sc)
                {
                    rem = 0;
                    sx++;
                }
            }
        }
        break;

    case CGL_IMG_COV8:
        for (col = 0; col < n; col++)
        {
            /* 0 draws nothing and 255 draws the ink **entirely** -- and 255 is a
               *store*, not a blend.
               That is not an optimisation, it is the only honest reading of the
               format: a coverage byte is 0..255 the way every image format's alpha
               is (PNG, GIF), so 255 has to mean opaque. Routing it through
               `cgl_color_blend_q8(dst, ink, 255)` instead would compute
               `(dst*1 + ink*255) >> 8`, i.e. let **1/256 of the destination show
               through a pixel the asset calls solid**. On a dark panel that reads
               as nothing; what it really costs is that "a solid sprite is not
               solid" cannot be stated, and the integer-scale claim ("the ink area
               is exactly w*h*scale^2") stops being checkable. Note the framework's
               own coverage runs 0..**256**, so this is also the one place the two
               conventions have to be reconciled explicitly.
               The side effect is the useful one: solid art takes the plain store
               path and only antialiased edges blend. */
            const uint16_t cov = (uint16_t)line[sx];

            if (cov != 0u)
            {
                uint16_t a = cov;

                if (ink_a != 256u)
                {
                    a = (uint16_t)(((uint32_t)a * ink_a) >> 8);
                }
                /* Re-tested *after* the opacity, because that is the order the two
                   effects actually compose in: ink alpha first, then "is what is
                   left fully opaque". Testing it before would make a solid sprite
                   ignore the canvas opacity entirely. */
                if (a >= 255u)
                {
                    dst[col] = ink;
                }
                else if (a != 0u)
                {
                    dst[col] = cgl_color_blend_q8(dst[col], ink, a);
                }
            }
            if (++rem >= sc)
            {
                rem = 0;
                sx++;
            }
        }
        break;

    case CGL_IMG_PAL8:
        if (img->has_key != 0u)
        {
            const uint16_t key = img->key;
            for (col = 0; col < n; col++)
            {
                const uint8_t idx = line[sx];
                if ((uint16_t)idx != key)
                {
                    dst[col] = img->pal[idx];
                }
                if (++rem >= sc)
                {
                    rem = 0;
                    sx++;
                }
            }
        }
        else
        {
            for (col = 0; col < n; col++)
            {
                dst[col] = img->pal[line[sx]];
                if (++rem >= sc)
                {
                    rem = 0;
                    sx++;
                }
            }
        }
        break;

    default: /* CGL_IMG_MASK1 */
        for (col = 0; col < n; col++)
        {
            /* bit 0 of each byte is the left-most pixel -- the font's convention
               (cgl_font.h), kept identical so one baker serves fonts, icons and
               images. */
            if ((line[(uint32_t)sx >> 3] & (uint8_t)(1u << (sx & 7))) != 0u)
            {
                dst[col] = ink;
            }
            if (++rem >= sc)
            {
                rem = 0;
                sx++;
            }
        }
        break;
    }
}

/** The first byte of source row `row`. `stride` (not `w`) is what spaces the rows,
    which is the whole reason the field exists -- see cgl_img_t::stride. */
CGL_AINLINE const uint8_t *img__line(const cgl_img_t *img, int16_t row)
{
    if (img->fmt == CGL_IMG_MASK1)
    {
        return img->data + ((uint32_t)row * (uint32_t)((img->stride + 7u) / 8u));
    }
    return img->data + ((uint32_t)row * img->stride * img__bpp(img->fmt));
}

void cgl_image_draw(cgl_canvas_t *c, const cgl_img_t *img, int16_t x, int16_t y,
                    uint8_t scale, cgl_color_t ink)
{
    cgl_point_t pan;
    cgl_rect_t clip;
    cgl_rect_t win;
    cgl_rect_t src_clip;
    int16_t sx0;
    int16_t sy0;
    int16_t dw;
    int16_t dh;
    int32_t r0;
    int32_t r1;
    int16_t row;
    int16_t dy;
    cgl_color_t *dst;
    bool warped;
    uint16_t ink_a;

    /* A primitive, not a widget: every one of these is a silent no-op, which is
       the rule cgl_icon_draw_mask() documents and this follows. Refusals are
       counted where there is a setter to refuse -- see cgl_image_rejected(). */
    if ((c == NULL) || (scale == 0u) || !img__ok(img))
    {
        return;
    }

    warped = (cgl_canvas_get_warp(c) != NULL);

    /* Primitive coordinates -> screen coordinates. clip is already in screen
       coordinates, so the tests below need no further adjustment (cgl_font.c
       says the same thing about the same step). */
    pan = cgl_canvas_get_pan(c);
    sx0 = (int16_t)(x + pan.x);
    sy0 = (int16_t)(y + pan.y);
    dw = (int16_t)((int32_t)img->w * (int32_t)scale);
    dh = (int16_t)((int32_t)img->h * (int32_t)scale);

    /* The whole point of the band binding: without this an 80 row image is walked
       80 times per band, i.e. 3440 row visits to put down 80 rows. With a warp
       the window is the band's **pre-image**, which is the only bound that is
       both correct and finite -- see cgl_canvas_src_window(). */
    win = cgl_canvas_src_window(c);
    if (cgl_rect_is_empty(win))
    {
        return;
    }
    /* Whole-image rejection first, so an off-screen picture costs two compares
       rather than a loop setup. */
    if ((sx0 > win.x1) || ((int32_t)sx0 + dw - 1 < win.x0) ||
        (sy0 > win.y1) || ((int32_t)sy0 + dh - 1 < win.y0))
    {
        return;
    }

    clip = cgl_canvas_get_clip(c);
    src_clip = cgl_canvas_get_src_clip(c);

    /* Which source rows can still put a pixel in this band? Source row r covers
       destination rows [sy0 + r*scale, sy0 + r*scale + scale - 1], so it
       intersects the window when
           sy0 + r*scale <= win.y1   and   sy0 + r*scale + scale - 1 >= win.y0
       i.e.  r <= (win.y1 - sy0)/scale  and  r >= (win.y0 - sy0 - scale + 1)/scale.
       Both bounds are int32 with the sign handled explicitly: C's `/` truncates
       towards zero, which is neither floor nor ceil for a negative numerator, and
       an off-by-one row here would silently drop the top (or bottom) row of every
       image on the page -- the kind of bug that looks like a bad asset. */
    {
        const int32_t lo = (int32_t)win.y0 - (int32_t)sy0 - (int32_t)scale + 1;
        const int32_t hi = (int32_t)win.y1 - (int32_t)sy0;

        r0 = (lo <= 0) ? 0 : ((lo + (int32_t)scale - 1) / (int32_t)scale);
        r1 = (hi < 0) ? -1 : (hi / (int32_t)scale);
    }
    if (r1 > (int32_t)img->h - 1)
    {
        r1 = (int32_t)img->h - 1;
    }
    if ((r0 < 0) || (r0 > r1))
    {
        return;
    }

    /* Per-primitive opacity: `ink_alpha_q8` is the same state cgl_canvas_arc()
       consults, and "this sprite at 40 %" is exactly what it means. COV8 is the
       only format that can honour it without turning a store into a blend, which
       is also why it is the format to reach for when an image has to fade. */
    ink_a = cgl_canvas_get_ink_alpha(c);
    if (ink_a > 256u)
    {
        ink_a = 256u;
    }

    if (!warped)
    {
        /*
         * Flat canvas: walk the **destination** rows the band actually contains and
         * let each one name its source row.
         *
         * The order matters and getting it wrong is silent. Iterating **source**
         * rows instead -- which is what a font rasteriser or an arc rasteriser
         * naturally does, because for those one source row really does land on one
         * destination row -- paints `scale` destination rows out of every `scale`
         * source rows, i.e. **one row each**, so a `scale` x `scale` block comes out
         * scaled horizontally and not at all vertically. At scale 2 that is half the
         * ink; at scale 5, a fifth. The result still looks like the picture, just
         * squashed, which is exactly the kind of defect that gets blamed on the
         * asset rather than on the rasteriser. The host test pins it with "the ink
         * area is exactly w*h*scale^2".
         *
         * Walking destination rows also happens to be the cheaper loop: its bound is
         * `cgl_canvas_src_window()` itself, with no round trip through the image's
         * height to work out which rows might still reach the band.
         */
        for (dy = win.y0; dy <= win.y1; dy++)
        {
            const int32_t rel = (int32_t)dy - (int32_t)sy0;
            const uint8_t *line;
            int16_t xlo;
            int16_t xhi;

            if ((rel < 0) || (rel >= (int32_t)dh))
            {
                continue;
            }
            if ((dy < clip.y0) || (dy > clip.y1))
            {
                continue;
            }
            dst = cgl_canvas_row(c, dy);
            if (dst == NULL)
            {
                continue;
            }
            line = img__line(img, (int16_t)(rel / (int32_t)scale));

            /* Trim to the clip so img__row does not walk columns whose store would
               be discarded, then re-base `src_col` to where the trimmed range
               actually starts -- the point img__row's comment is about. */
            xlo = (sx0 > clip.x0) ? sx0 : clip.x0;
            xhi = (sx0 + dw - 1 < clip.x1) ? (int16_t)(sx0 + dw - 1) : clip.x1;
            if (xlo > xhi)
            {
                continue;
            }
            img__row(dst + xlo, line, (int16_t)((xlo - sx0) / (int16_t)scale),
                     (int16_t)(xhi - xlo + 1), img, scale, ink, ink_a);
        }
        return;
    }

    /*
     * Warp installed: the walk is **by source row**, and the two paths differ
     * deliberately rather than inconsistently.
     *
     *   - the row map is monotone and typically moves a source row by 0 or 1
     *     destination rows, so the `scale` source rows of a block land on `scale`
     *     *different* destination rows and the block is not a rectangle any more.
     *     There is nothing to fill; there are `scale` separate one-row draws, and
     *     the vertical scale falls out for free because every source row from
     *     `r*scale` to `r*scale+scale-1` is in the walk.
     *   - a destination row can also be the landing point of several source rows
     *     (the map compresses), so the loop has to be willing to write the same
     *     destination row more than once rather than assume one source row owns it.
     *
     * The other two obligations are the ones cgl_font.c lists: map to find out where
     * a source row lands, and test `src_clip` in **source** coordinates (that is
     * what `src_clip` is for -- see cgl_canvas.h).
     */
    for (row = (int16_t)r0; row <= (int16_t)r1; row++)
    {
        const int16_t py = (int16_t)(sy0 + ((int32_t)row * (int32_t)scale));
        const uint8_t *line = img__line(img, row);
        const int16_t dest = cgl_canvas_map_y(c, py);
        int16_t col;

        if ((dest < clip.y0) || (dest > clip.y1))
        {
            continue;
        }
        dst = cgl_canvas_row(c, dest);
        if (dst == NULL)
        {
            continue;
        }
        for (col = 0; col < dw; col++)
        {
            const int16_t lx = (int16_t)(sx0 + col);
            int16_t dx;

            if ((lx < src_clip.x0) || (lx > src_clip.x1))
            {
                continue;
            }
            dx = cgl_canvas_map_x(c, lx, py);
            if ((dx < clip.x0) || (dx > clip.x1))
            {
                continue;
            }
            img__row(dst + dx, line, (int16_t)(col / (int16_t)scale), 1, img, scale,
                     ink, ink_a);
        }
    }
}

/* -------------------------------------------------------------------------- */
/* the image widget                                                            */
/* -------------------------------------------------------------------------- */

/** Centre-preserving resize of `frame` to exactly w x h. */
static void img__fit_rect(cgl_rect_t frame, int16_t w, int16_t h, cgl_rect_t *out)
{
    const int16_t cx = (int16_t)(frame.x0 + (cgl_rect_width(frame) / 2));
    const int16_t cy = (int16_t)(frame.y0 + (cgl_rect_height(frame) / 2));

    out->x0 = (int16_t)(cx - (w / 2));
    out->y0 = (int16_t)(cy - (h / 2));
    out->x1 = (int16_t)(out->x0 + w - 1);
    out->y1 = (int16_t)(out->y0 + h - 1);
}

/** True when the two rectangles differ, so a setter can skip the repaint. */
CGL_AINLINE bool img__rect_eq(cgl_rect_t a, cgl_rect_t b)
{
    return (a.x0 == b.x0) && (a.y0 == b.y0) && (a.x1 == b.x1) && (a.y1 == b.y1);
}

/** The colour the picture is actually painted with, after `disabled`. */
static cgl_color_t image__ink(const cgl_image_t *im)
{
    if (im->disabled != 0u)
    {
        return cgl_color_lerp_q8(im->ink, im->bg, IMAGE__DISABLED_MIX);
    }
    return im->ink;
}

/** Where the picture's top-left corner sits inside the frame, or the frame's own
    corner when it does not fit (so the draw is still inside the frame). */
static void image__origin(const cgl_image_t *im, int16_t *ox, int16_t *oy)
{
    const int16_t gw = cgl_img_w(im->img, im->scale);
    const int16_t gh = cgl_img_h(im->img, im->scale);
    int16_t x = im->base.frame.x0;

    switch (im->align)
    {
    case CGL_ALIGN_CENTER:
        x = (int16_t)(im->base.frame.x0 + ((cgl_rect_width(im->base.frame) - gw) / 2));
        break;
    case CGL_ALIGN_RIGHT:
        x = (int16_t)(im->base.frame.x1 - gw + 1);
        break;
    default: /* CGL_ALIGN_LEFT */
        break;
    }
    /* A picture wider than its frame is clamped to the left edge rather than
       centred to a negative x: half of a too-wide picture is at least a
       recognisable shape, and the clip the walker installs turns the rest into
       "drawn, then cut", which is the honest failure. `cgl_image_fit()` is how to
       make it not happen. */
    if (x < im->base.frame.x0)
    {
        x = im->base.frame.x0;
    }
    *ox = x;
    *oy = (int16_t)(im->base.frame.y0 + ((cgl_rect_height(im->base.frame) - gh) / 2));
    if (*oy < im->base.frame.y0)
    {
        *oy = im->base.frame.y0;
    }
}

static void image__draw(cgl_widget_t *w, cgl_canvas_t *c)
{
    cgl_image_t *im = (cgl_image_t *)w;
    int16_t ox;
    int16_t oy;

    /* Self-clearing: the frame is this widget's bounding box and the framework
       gives it no background to show through (CytGL manual, section 16.1). */
    cgl_canvas_fill_rect(c, w->frame, im->bg);

    if (im->img == NULL)
    {
        return; /* a widget with no asset is a background, not an error */
    }
    image__origin(im, &ox, &oy);
    cgl_image_draw(c, im->img, ox, oy, im->scale, image__ink(im));
}

static const cgl_widget_vt_t image__vt = {
    /* Designated initialisers, never positional: cgl_widget_vt_t grows members as
       the framework evolves and positional initialisation silently shifts. */
    .type = "image",
    .draw = image__draw,
    .update = NULL,
    /* .event stays NULL: a still picture is decoration. An image that should *do*
       something is a cgl_button whose page draws a picture on it. */
    .event = NULL,
};

void cgl_image_init(cgl_image_t *im, const char *name, cgl_rect_t frame,
                    cgl_color_t ink, cgl_color_t bg)
{
    cgl_widget_init(&im->base, &image__vt, name, frame);
    im->img = NULL;
    im->ink = ink;
    im->bg = bg;
    im->scale = 1u;
    im->align = (uint8_t)CGL_ALIGN_CENTER;
    im->disabled = 0u;
}

void cgl_image_set_img(cgl_image_t *im, const cgl_img_t *img)
{
    if (im->img != img)
    {
        im->img = img;
        cgl_widget_invalidate(&im->base);
    }
}

void cgl_image_set_colors(cgl_image_t *im, cgl_color_t ink, cgl_color_t bg)
{
    if ((im->ink != ink) || (im->bg != bg))
    {
        im->ink = ink;
        im->bg = bg;
        cgl_widget_invalidate(&im->base);
    }
}

void cgl_image_set_scale(cgl_image_t *im, uint8_t scale)
{
    if ((scale == 0u) || (scale > (uint8_t)CGL_CFG_IMAGE_MAX_SCALE))
    {
        s_image_rejected++;
        return;
    }
    if (im->scale != scale)
    {
        im->scale = scale;
        cgl_widget_invalidate(&im->base);
    }
}

uint8_t cgl_image_get_scale(const cgl_image_t *im)
{
    return im->scale;
}

void cgl_image_set_align(cgl_image_t *im, cgl_align_t align)
{
    const uint8_t a = (uint8_t)align;

    if (im->align != a)
    {
        im->align = a;
        cgl_widget_invalidate(&im->base);
    }
}

void cgl_image_set_disabled(cgl_image_t *im, bool disabled)
{
    const uint8_t d = disabled ? 1u : 0u;

    if (im->disabled != d)
    {
        im->disabled = d;
        cgl_widget_invalidate(&im->base);
    }
}

bool cgl_image_is_disabled(const cgl_image_t *im)
{
    return im->disabled != 0u;
}

void cgl_image_fit(cgl_image_t *im)
{
    cgl_rect_t f;
    const int16_t w = cgl_img_w(im->img, im->scale);
    const int16_t h = cgl_img_h(im->img, im->scale);

    if ((w <= 0) || (h <= 0))
    {
        return; /* no asset yet: there is no size to fit to, and that is not an error */
    }
    img__fit_rect(im->base.frame, w, h, &f);
    if (!img__rect_eq(f, im->base.frame))
    {
        im->base.frame = f;
        cgl_widget_invalidate(&im->base);
    }
}

/* -------------------------------------------------------------------------- */
/* the sprite widget                                                           */
/* -------------------------------------------------------------------------- */

static const cgl_widget_vt_t sprite__vt;

uint16_t cgl_sprite_frames(const cgl_sprite_t *sp)
{
    uint16_t cols;
    uint16_t rows;

    if ((sp == NULL) || (sp->sheet == NULL) || (sp->cell_w == 0u) || (sp->cell_h == 0u))
    {
        return 0u;
    }
    cols = (uint16_t)(sp->sheet->w / sp->cell_w);
    rows = (uint16_t)(sp->sheet->h / sp->cell_h);
    if ((cols == 0u) || (rows == 0u))
    {
        return 0u;
    }
    return (uint16_t)(cols * rows);
}

cgl_rect_t cgl_sprite_cell(const cgl_sprite_t *sp, uint16_t index)
{
    const uint16_t n = cgl_sprite_frames(sp);
    uint16_t cols;

    if (n == 0u)
    {
        return cgl_rect_none();
    }
    if (index >= n)
    {
        index = (uint16_t)(n - 1u);
    }
    cols = (uint16_t)(sp->sheet->w / sp->cell_w);
    return cgl_rect_wh((int16_t)((uint32_t)(index % cols) * sp->cell_w),
                       (int16_t)((uint32_t)(index / cols) * sp->cell_h),
                       (int16_t)sp->cell_w, (int16_t)sp->cell_h);
}

void cgl_sprite_init(cgl_sprite_t *sp, const char *name, cgl_rect_t frame,
                     cgl_color_t ink, cgl_color_t bg)
{
    cgl_widget_init(&sp->base, &sprite__vt, name, frame);
    sp->sheet = NULL;
    sp->ink = ink;
    sp->bg = bg;
    sp->acc_ms = 0u;
    sp->cell_w = 0u;
    sp->cell_h = 0u;
    sp->frame = 0u;
    sp->frame_ms = 80u;
    sp->scale = 1u;
    sp->align = (uint8_t)CGL_ALIGN_CENTER;
    sp->playing = 0u;
    sp->pingpong = 0u;
    sp->dir = 1;
}

void cgl_sprite_set_sheet(cgl_sprite_t *sp, const cgl_img_t *sheet,
                         uint16_t cell_w, uint16_t cell_h)
{
    if ((sheet == NULL) || (cell_w == 0u) || (cell_h == 0u) ||
        (sheet->w < cell_w) || (sheet->h < cell_h))
    {
        s_sprite_rejected++;
        return;
    }
    /* Refused rather than clamped, and the reason is worth stating: a 1120 px
       strip asked for 90 px cells would divide down to 12 frames instead of 14,
       and the animation would look like a working page that plays the wrong
       number of frames. A count that is wrong *and* plausible is exactly the
       failure this framework's counters exist to catch. */
    if (((sheet->w % cell_w) != 0u) || ((sheet->h % cell_h) != 0u))
    {
        s_sprite_rejected++;
        return;
    }
    if ((sp->sheet != sheet) || (sp->cell_w != cell_w) || (sp->cell_h != cell_h))
    {
        sp->sheet = sheet;
        sp->cell_w = cell_w;
        sp->cell_h = cell_h;
        sp->frame = 0u;
        sp->acc_ms = 0u;
        sp->dir = 1;
        cgl_widget_invalidate(&sp->base);
    }
}

void cgl_sprite_set_frame(cgl_sprite_t *sp, uint16_t index)
{
    const uint16_t n = cgl_sprite_frames(sp);
    uint16_t f = index;

    if (n == 0u)
    {
        return;
    }
    if (f >= n)
    {
        f = (uint16_t)(n - 1u);
    }
    if (sp->frame != f)
    {
        sp->frame = f;
        /* A manual jump restarts the dwell, so a tap is not immediately
           overwritten by the next tick. */
        sp->acc_ms = 0u;
        sp->dir = 1;
        cgl_widget_invalidate(&sp->base);
    }
}

uint16_t cgl_sprite_get_frame(const cgl_sprite_t *sp)
{
    return sp->frame;
}

void cgl_sprite_set_frame_ms(cgl_sprite_t *sp, uint16_t ms)
{
    /* No invalidate: the dwell time changes no pixel until the next step, and a
       widget that invalidates when nothing moved is what makes a page repaint its
       whole tree for no reason. */
    sp->frame_ms = ms;
}

void cgl_sprite_set_playing(cgl_sprite_t *sp, bool playing)
{
    sp->playing = playing ? 1u : 0u; /* same reasoning as above: nothing moved */
}

bool cgl_sprite_is_playing(const cgl_sprite_t *sp)
{
    return sp->playing != 0u;
}

void cgl_sprite_set_pingpong(cgl_sprite_t *sp, bool pingpong)
{
    sp->pingpong = pingpong ? 1u : 0u;
    sp->dir = 1; /* whatever the new mode is, it starts heading forward */
}

void cgl_sprite_set_colors(cgl_sprite_t *sp, cgl_color_t ink, cgl_color_t bg)
{
    if ((sp->ink != ink) || (sp->bg != bg))
    {
        sp->ink = ink;
        sp->bg = bg;
        cgl_widget_invalidate(&sp->base);
    }
}

void cgl_sprite_set_scale(cgl_sprite_t *sp, uint8_t scale)
{
    if ((scale == 0u) || (scale > (uint8_t)CGL_CFG_IMAGE_MAX_SCALE))
    {
        s_sprite_rejected++;
        return;
    }
    if (sp->scale != scale)
    {
        sp->scale = scale;
        cgl_widget_invalidate(&sp->base);
    }
}

void cgl_sprite_set_align(cgl_sprite_t *sp, cgl_align_t align)
{
    const uint8_t a = (uint8_t)align;

    if (sp->align != a)
    {
        sp->align = a;
        cgl_widget_invalidate(&sp->base);
    }
}

void cgl_sprite_fit(cgl_sprite_t *sp)
{
    cgl_rect_t f;
    const int16_t w = (int16_t)((int32_t)sp->cell_w * (int32_t)sp->scale);
    const int16_t h = (int16_t)((int32_t)sp->cell_h * (int32_t)sp->scale);

    if ((w <= 0) || (h <= 0))
    {
        return;
    }
    img__fit_rect(sp->base.frame, w, h, &f);
    if (!img__rect_eq(f, sp->base.frame))
    {
        sp->base.frame = f;
        cgl_widget_invalidate(&sp->base);
    }
}

static void sprite__draw(cgl_widget_t *w, cgl_canvas_t *c)
{
    cgl_sprite_t *sp = (cgl_sprite_t *)w;
    cgl_img_t view;
    int16_t ox;
    int16_t oy;
    const int16_t gw = (int16_t)((int32_t)sp->cell_w * (int32_t)sp->scale);
    const int16_t gh = (int16_t)((int32_t)sp->cell_h * (int32_t)sp->scale);
    int16_t x = w->frame.x0;

    /* Self-clearing, like every widget here (CytGL manual 16.1): the frame is the
       bounding box and there is no previous frame to show through. Clearing it
       every band is also what keeps a 14 frame animation from leaving the
       previous frame's silhouette behind it. */
    cgl_canvas_fill_rect(c, w->frame, sp->bg);

    if (cgl_sprite_frames(sp) == 0u)
    {
        return;
    }

    switch (sp->align)
    {
    case CGL_ALIGN_CENTER:
        x = (int16_t)(w->frame.x0 + ((cgl_rect_width(w->frame) - gw) / 2));
        break;
    case CGL_ALIGN_RIGHT:
        x = (int16_t)(w->frame.x1 - gw + 1);
        break;
    default:
        break;
    }
    if (x < w->frame.x0)
    {
        x = w->frame.x0;
    }
    ox = x;
    oy = (int16_t)(w->frame.y0 + ((cgl_rect_height(w->frame) - gh) / 2));
    if (oy < w->frame.y0)
    {
        oy = w->frame.y0;
    }

    /* One view descriptor on the **stack**, derived every frame, rather than a
       stored `cgl_img_t`: 24 bytes of RAM that every sprite widget would pay for
       a rectangle two multiplications already produce. */
    if (!cgl_img_sub(sp->sheet, cgl_sprite_cell(sp, sp->frame), &view))
    {
        return; /* cgl_img_sub already counted it */
    }
    cgl_image_draw(c, &view, ox, oy, sp->scale, sp->ink);
}

/** Advance the index by one step, honouring the wrap / ping-pong rule. */
static void sprite__step(cgl_sprite_t *sp)
{
    const uint16_t n = cgl_sprite_frames(sp);
    int16_t next;

    if (n < 2u)
    {
        return;
    }
    if (sp->pingpong == 0u)
    {
        sp->frame = (uint16_t)(((uint16_t)sp->frame + 1u >= n) ? 0u
                                                                    : (uint16_t)(sp->frame + 1u));
        return;
    }

    /* The direction lives in an explicit byte rather than being folded into the
       index. The saving would be one byte of RAM on a widget that is only worth
       having on a board with hundreds of kilobytes of it, and the price of
       folding it in is a loop that walks the same accumulator backwards -- the
       kind of code that is correct on the day it is written and on no later one.

       The two overshoot cases land on **n - 2** and **1**, not on **n - 1** and
       **0**: the step that overshot came *from* there, so stopping on the endpoint
       instead holds it for one extra tick. That is not a subtle difference -- it
       makes the sequence 0,1,2,**2**,1,0,**0** instead of 0,1,2,1,0,1,2, which is
       exactly the "the ends of the animation stick" bug ping-pong exists to
       remove. Only a test asserting the whole sequence rather than "it changed"
       would have caught it. */
    next = (int16_t)((int16_t)sp->frame + (int16_t)sp->dir);
    if (next >= (int16_t)n)
    {
        next = (int16_t)(n - 2u);
        sp->dir = -1;
    }
    else if (next < 0)
    {
        next = 1;
        sp->dir = 1;
    }
    sp->frame = (uint16_t)next;
}

static void sprite__update(cgl_widget_t *w, uint32_t dt_ms)
{
    cgl_sprite_t *sp = (cgl_sprite_t *)w;
    uint32_t step;
    uint16_t before;

    if ((sp->playing == 0u) || (cgl_sprite_frames(sp) < 2u))
    {
        return;
    }

    /* frame_ms == 0 means "advance once per update", which is what makes the
       widget testable deterministically: a host test calls update() N times and
       lands on frame N without a clock. */
    step = (sp->frame_ms == 0u) ? 1u : sp->frame_ms;

    before = sp->frame;
    sp->acc_ms += dt_ms;
    while (sp->acc_ms >= step)
    {
        sp->acc_ms -= step;
        sprite__step(sp);
    }

    if (sp->frame != before)
    {
        cgl_widget_invalidate(&sp->base);
    }
}

static const cgl_widget_vt_t sprite__vt = {
    /* Designated initialisers, never positional (see cgl_widget_vt_t). */
    .type = "sprite",
    .draw = sprite__draw,
    .update = sprite__update,
    /* .event is NULL: playing an animation is not an interaction. A control whose
       state the user changes is a cgl_button / cgl_toggle; a sprite is what the
       page draws beside it. */
    .event = NULL,
};