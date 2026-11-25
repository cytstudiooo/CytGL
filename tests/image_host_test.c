// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    image_host_test.c
  * @brief   Spec of the image module (src/core/cgl_image.c).
  *
  *  An image is the first framework primitive that walks a **two dimensional**
  *  shape of its own, and almost every bug in that category is invisible in a
  *  picture: a stride read as a width shears the image by one row per line and
  *  still looks like an image; a bit read in the wrong order still looks like an
  *  icon; a row bound that is one row short drops the bottom edge and nobody
  *  notices. So the claims below are ordered so that each one is a bug the
  *  previous section cannot hide.
  *
  *  The claims, in order:
  *
  *    1. **No cross-band seam.** Drawing one picture once into the whole screen as
  *       a single band, and drawing it 43 times through 4-row bands, produce
  *       **byte-identical** results -- for every format. This is the framework's
  *       standard band test and it is the one that catches a row bound computed
  *       with the wrong rounding, because a 4-row band is the only geometry here
  *       in which "one row off" shows up at all.
  *    2. **Stride is not width.** A view onto one cell of a 3-cell strip is two
  *       pixels wide while the table rows are still six wide; every row of the
  *       view is asserted against the right parent row. Indexing by `w` shears by
  *       one cell per row, which is what this section is for.
  *    3. **MASK1 and cgl_icon agree byte for byte.** The same 12x2 mask handed to
  *       `cgl_icon_draw_mask()` and to `cgl_image_draw()` must produce identical
  *       pixels, at **zero tolerance**. The two formats share a bit order by
  *       convention only, and a convention that is not asserted is one that can
  *       drift.
  *    4. **COV8 blends through the framework's one formula.** Coverage 0 leaves the
  *       destination untouched, 255 makes it exactly `ink`, and a middle value
  *       equals `cgl_color_blend_q8()` **exactly** -- not to within a tolerance.
  *    5. **A colour key costs nothing and touches nothing else.**
  *    6. **Integer scale.** A solid image's ink area is exactly `w*h*scale^2` and
  *       each source pixel is a `scale` x `scale` block -- not "about", and not the
  *       same area at a different scale.
  *    7. **Self-clearing, pan, clip, alignment.**
  *    8. **Refusals are counted, not swallowed.**
  *    9. **The sprite.** The frame count is *derived*; the cells are where they
  *       say; wrapping and ping-pong produce the exact index sequences; and
  *       `frame_ms == 0` makes the advance deterministic, which is what lets it be
  *       tested without a clock.
  *   10. **A real baked asset**, so the loop between this rasteriser and the baker
  *       that feeds it is closed rather than assumed.
  *
  *  Build & run
  *  -----------
  *      cmake -B build/host -DCYTGL_BUILD_TESTS=ON
  *      cmake --build build/host
  *      ctest --test-dir build/host -R image_test --output-on-failure
  *
  *  Writes build/image_test.ppm / .bmp.
  ******************************************************************************
  */
#include <stdio.h>

#include <cytgl/cgl_image.h>
#include <cytgl/cgl_icon.h> /* only for section 3: the cross-check */
#include <cytgl/cytgl_config.h>
#include "test_image_out.h"
#include "astro_asset.h" /* tools/mkbmp.py --scale 2 --format cov8 on a real PNG */

#define FB_W CGL_CFG_SCREEN_W
#define FB_H CGL_CFG_SCREEN_H
#define BAND CGL_CFG_BAND_H

#define PX(x, y) s_fb[((int32_t)(y) * (int32_t)FB_W) + (int32_t)(x)]

#define C_BG CGL_RGB565(16, 18, 24)
#define C_INK CGL_RGB565(255, 176, 32) /* CGL_COLOR_AMBER */
/*
 * The sentinel is **magenta**, not the obvious green, because one of the fixtures
 * is green and RGB565 has room for exactly one value: a sentinel that equals a
 * fixture colour makes every "was this pixel touched?" check silently true for
 * the wrong reason. (It really did: the first run of this file reported "a
 * sentinel survived at 71,51" on a pixel that was the fixture's own green.)
 */
#define C_OUT CGL_RGB565(255, 0, 255)    /* sentinel, matches no fixture colour */
#define C_RED CGL_RGB565(255, 0, 0)
#define C_GRN CGL_RGB565(0, 255, 0)
#define C_BLU CGL_RGB565(0, 0, 255)
#define C_YEL CGL_RGB565(255, 255, 0)

/* -------------------------------------------------------------------------- */
/* fixtures: tiny, asymmetric, and every one of them written with designated   */
/* initialisers -- the same rule cgl_widget_vt_t documents, applied here       */
/* because a fixture built with positional initialisers breaks silently the    */
/* day a field is added to the struct.                                         */
/* -------------------------------------------------------------------------- */

/*
 * Everything here is 2, 3 or 12 pixels across. That is not minimalism for its own
 * sake: a fixture whose width is a divisor of nothing makes a **stride** mistake
 * show up, and a fixture taller than one row makes a **row bound** mistake show
 * up. A 1x1 fixture would pass a rasteriser that ignores both.
 */

/** 3 x 2 RGB565, every pixel a different colour, so any shift is unmistakable. */
static const uint8_t RGB3X2[] = {
    0xF8u, 0x00u, 0x07u, 0xE0u, 0x00u, 0x1Fu, /* row 0 */
    0x00u, 0x1Fu, 0xFFu, 0xE0u, 0x07u, 0x00u, /* row 1 */
};
static const cgl_img_t IMG_RGB = {
    .w = 3u, .h = 2u, .stride = 3u, .bytes = 12u,
    .fmt = CGL_IMG_RGB565, .n_pal = 0u, .has_key = 0u, .reserved = 0u, .key = 0u,
    .data = RGB3X2, .pal = NULL,
};

/** The same pixels with the **middle of row 1** declared as the colour key. */
static const cgl_img_t IMG_RGB_KEY = {
    .w = 3u, .h = 2u, .stride = 3u, .bytes = 12u,
    .fmt = CGL_IMG_RGB565, .n_pal = 0u, .has_key = 1u, .reserved = 0u, .key = C_BLU,
    .data = RGB3X2, .pal = NULL,
};

/**
 * 3 x 2 COV8 with coverage 0 in the **middle** of row 0, not at an edge: a
 * rasteriser that wrote "nothing" where the coverage is 0 still gets an edge
 * right, and the interior is what proves the hole is a hole.
 */
static const uint8_t COV3X2[] = {
    255u, 128u, 0u,
    0u, 64u, 255u,
};
static const cgl_img_t IMG_COV = {
    .w = 3u, .h = 2u, .stride = 3u, .bytes = 6u,
    .fmt = CGL_IMG_COV8, .n_pal = 0u, .has_key = 0u, .reserved = 0u, .key = 0u,
    .data = COV3X2, .pal = NULL,
};

/**
 * 4 x 1 PAL8 with index 0 keyed: three colours and a hole.
 *
 * The palette has **four** entries even though only three are ever shown, because
 * the indices in the table are absolute and index 0 is the hole: a three entry
 * array makes indices 1..3 read one and two entries past its end, which the
 * rasteriser faithfully does. (The first run of this file read a dark green where
 * a blue was expected -- which is exactly what happened to lie in memory next to
 * that array. A fixture that is off by one index is indistinguishable from a
 * rasteriser that is.) Entry 0 is a colour nothing can select, so its value is
 * arbitrary and is marked as such.
 */
static const uint8_t PAL4X1[] = { 0u, 1u, 2u, 3u };
static const cgl_color_t PAL4X1_RGB[] = {
    CGL_RGB565(1, 1, 1), /* index 0: the keyed hole; never stored, value arbitrary */
    C_RED, C_GRN, C_BLU,
};
static const cgl_img_t IMG_PAL = {
    .w = 4u, .h = 1u, .stride = 4u, .bytes = 4u,
    .fmt = CGL_IMG_PAL8, .n_pal = 4u, .has_key = 1u, .reserved = 0u, .key = 0u,
    .data = PAL4X1, .pal = PAL4X1_RGB,
};

/**
 * 12 x 2 MASK1: lit at (0,0) and (11,1) only -- two bytes per row, asymmetric in
 * both axes. A mirrored reading lights a different pair of pixels; a transposed
 * one lights a third pair. This is deliberately the same fixture cgl_icon uses:
 * section 3 compares the two rasterisers on it byte for byte.
 */
static const uint8_t MSK12X2[] = {
    0x01u, 0x00u, /* row 0: column 0                  */
    0x00u, 0x08u, /* row 1: column 8 + 3 = column 11   */
};
static const cgl_img_t IMG_MASK = {
    .w = 12u, .h = 2u, .stride = 12u, .bytes = 4u,
    .fmt = CGL_IMG_MASK1, .n_pal = 0u, .has_key = 0u, .reserved = 0u, .key = 0u,
    .data = MSK12X2, .pal = NULL,
};
static const cgl_icon_mask_t ICON12 = { 12u, 2u, 4u, MSK12X2 };

/**
 * A **3-cell strip** of 2 x 2 frames, every cell a different colour. It exists so
 * that a sub-rectangle view is narrower than the table's rows -- the only geometry
 * in which reading a row by the view's width instead of the strip's shows up, as a
 * one-cell shear per row.
 *
 * **Row-major across the cells**, which is what a strip is: row 0 is
 * (cell0.a, cell0.b, cell1.a, cell1.b, cell2.a, cell2.b), and row 1 repeats the
 * pattern. Writing it frame-major (all of cell 0's rows, then all of cell 1's)
 * produces a table that decodes into a correct-looking picture **only for cell 0**,
 * so the mistake survives every section that draws the strip as a whole and shows
 * up exactly where it should: in the sub-rectangle views of sections 2 and 9.
 *
 * Spelled as raw RGB565 **bytes**, not as `C_RED` and friends: those are
 * `cgl_color_t` (a uint16), and putting one in a `uint8_t[]` narrows silently and
 * lands a different value in the table than it looks like it should. An asset
 * fixture that means something other than what it says is the last thing a test
 * needs.
 */
static const uint8_t STRIP[] = {
    /* row 0: red red | green green | blue blue   (each cell's top row) */
    0xF8u, 0x00u, 0xF8u, 0x00u, 0x07u, 0xE0u, 0x07u, 0xE0u, 0x00u, 0x1Fu, 0x00u, 0x1Fu,
    /* row 1: blue blue | green green | yellow yellow   (each cell's bottom row) */
    0x00u, 0x1Fu, 0x00u, 0x1Fu, 0x07u, 0xE0u, 0x07u, 0xE0u, 0xFFu, 0xE0u, 0xFFu, 0xE0u,
};
static const cgl_img_t IMG_STRIP = {
    .w = 6u, .h = 2u, .stride = 6u, .bytes = 12u,
    .fmt = CGL_IMG_RGB565, .n_pal = 0u, .has_key = 0u, .reserved = 0u, .key = 0u,
    .data = STRIP, .pal = NULL,
};

/** 2 x 2 solid COV8 at full coverage: the "exactly w*h*scale^2" fixture. */
static const uint8_t COVSOLID[] = { 255u, 255u, 255u, 255u };
static const cgl_img_t IMG_SOLID = {
    .w = 2u, .h = 2u, .stride = 2u, .bytes = 4u,
    .fmt = CGL_IMG_COV8, .n_pal = 0u, .has_key = 0u, .reserved = 0u, .key = 0u,
    .data = COVSOLID, .pal = NULL,
};

/** A descriptor that is deliberately incoherent, for the primitive's refusals. */
static const cgl_img_t IMG_NOPAL = {
    .w = 4u, .h = 1u, .stride = 4u, .bytes = 4u,
    .fmt = CGL_IMG_PAL8, .n_pal = 4u, .has_key = 1u, .reserved = 0u, .key = 0u,
    .data = PAL4X1, .pal = NULL,
};
static const cgl_img_t IMG_BADFMT = {
    .w = 4u, .h = 1u, .stride = 4u, .bytes = 4u,
    .fmt = 99u, .n_pal = 0u, .has_key = 0u, .reserved = 0u, .key = 0u,
    .data = PAL4X1, .pal = NULL,
};

/* -------------------------------------------------------------------------- */

static cgl_color_t s_fb[FB_W * FB_H];
static cgl_color_t s_a[FB_W * FB_H];
static cgl_color_t s_b[FB_W * FB_H];
static cgl_canvas_t s_canvas;
static cgl_image_t s_im;
static cgl_sprite_t s_sp;

static int s_fails = 0;
static uint32_t s_damage = 0u;

#define CHECK(cond, ...)                               \
    do                                                 \
    {                                                  \
        if (!(cond))                                   \
        {                                              \
            s_fails++;                                 \
            printf("  FAIL: ");                        \
            printf(__VA_ARGS__);                       \
            printf("   [%s:%d]\n", __FILE__, __LINE__); \
        }                                              \
    } while (0)

static void damage_sink(cgl_rect_t r, void *user)
{
    (void)r;
    (void)user;
    s_damage++;
}

static void fill_sentinel(void)
{
    int32_t i;

    for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
    {
        s_fb[i] = C_OUT;
    }
}

/** Paint a widget once, with the canvas covering the **whole** screen. */
static void draw_whole(cgl_widget_t *root)
{
    cgl_canvas_init(&s_canvas, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);
    cgl_widget_draw_tree(root, &s_canvas);
}

/**
 * Paint a widget once per `CGL_CFG_BAND_H`-row band, the way the display layer
 * does -- and the way takes a moment to get right, so it is spelled out here
 * rather than left as a detail.
 *
 * `cgl_canvas_init(c, buf, w, h, origin_y)` has **two independent** jobs: `buf`
 * decides *where in memory* row `origin_y` lands, and `origin_y` decides *which*
 * screen rows are addressable. `cgl_canvas_row(c, y)` returns
 * `buf + (y - origin_y) * w`, so the buffer's own offset is never added. Handing
 * it the whole framebuffer with `h = BAND` therefore does **not** render band
 * `by` into framebuffer rows `by..by+3`; it renders it into rows `0..3`, over and
 * over, once per band. `cgl_display_present()` never falls into this because it
 * owns one buffer per band (`d->band[cur]`); rendering into a single framebuffer
 * has to say `fb + by * FB_W`, which is what makes the two renderings below
 * comparable at all.
 */
static void draw_banded(cgl_widget_t *root)
{
    int16_t by;

    for (by = 0; by < FB_H; by += BAND)
    {
        cgl_canvas_init(&s_canvas, s_fb + ((int32_t)by * FB_W), (int16_t)FB_W,
                        (int16_t)BAND, by);
        cgl_widget_draw_tree(root, &s_canvas);
    }
}

static int32_t count_of(cgl_color_t want)
{
    int32_t n = 0;
    int32_t i;

    for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
    {
        if (s_fb[i] == want)
        {
            n++;
        }
    }
    return n;
}

/** Is the sentinel still here? ("nothing touched this pixel") */
static bool untouched(int16_t x, int16_t y)
{
    return PX(x, y) == C_OUT;
}

/** Copy s_fb into dst. */
static void snap(cgl_color_t *dst)
{
    int32_t i;

    for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
    {
        dst[i] = s_fb[i];
    }
}

/** First differing pixel between two snapshots, or -1. */
static int32_t first_diff(const cgl_color_t *a, const cgl_color_t *b)
{
    int32_t i;

    for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
    {
        if (a[i] != b[i])
        {
            return i;
        }
    }
    return -1;
}

static int32_t n_diff(const cgl_color_t *a, const cgl_color_t *b)
{
    int32_t i;
    int32_t n = 0;

    for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
    {
        if (a[i] != b[i])
        {
            n++;
        }
    }
    return n;
}

/** Print up to `max` of the first differing pixels, so a failure says *where*. */
static void report_diffs(const cgl_color_t *a, const cgl_color_t *b, int32_t max)
{
    int32_t i;
    int32_t shown = 0;

    printf("       ");
    for (i = 0; i < (int32_t)(FB_W * FB_H) && shown < max; i++)
    {
        if (a[i] != b[i])
        {
            printf("(%d,%d: %04X vs %04X) ", (int)(i % FB_W), (int)(i / FB_W),
                   (unsigned)a[i], (unsigned)b[i]);
            shown++;
        }
    }
    printf("\n");
}

/** A small image widget whose frame is exactly its asset, for the exact-pixel sections. */
static void image_exact(const cgl_img_t *img, int16_t x, int16_t y, cgl_color_t ink)
{
    cgl_image_init(&s_im, "im", cgl_rect_wh(x, y, img->w, img->h), ink, C_BG);
    cgl_image_set_img(&s_im, img);
    draw_whole(&s_im.base);
}

int main(void)
{
    int32_t i;

    printf("=== cgl_image: flash-resident assets, a band-bound rasteriser ===\n");
    printf("sizeof(cgl_img_t)=%u  cgl_image_t=%u  cgl_sprite_t=%u   "
           "MAX_SCALE=%d  band=%d  screen %dx%d\n",
           (unsigned)sizeof(cgl_img_t), (unsigned)sizeof(cgl_image_t),
           (unsigned)sizeof(cgl_sprite_t), (int)CGL_CFG_IMAGE_MAX_SCALE,
           (int)BAND, (int)FB_W, (int)FB_H);
    /* The colour constants, printed: every exact-pixel check below names one, and
       a mismatch in RGB565 arithmetic is otherwise a number to decode by hand. */
    printf("palette: bg=%04X ink=%04X sentinel=%04X  red=%04X green=%04X blue=%04X "
           "yellow=%04X\n\n",
           (unsigned)C_BG, (unsigned)C_INK, (unsigned)C_OUT, (unsigned)C_RED,
           (unsigned)C_GRN, (unsigned)C_BLU, (unsigned)C_YEL);

    cgl_widget_set_damage_sink(damage_sink, NULL);

    /* ----------------------------------------------------------------------- */
    printf("== 1) No cross-band seam: %d bands == one whole-screen band ==\n",
           (int)(FB_H / BAND));
    /* ----------------------------------------------------------------------- */
    /*
     * The reference is drawn with the canvas covering all 172 rows at once, so the
     * row walk sees the whole picture. The banded pass sees four rows at a time and
     * has to work out for itself which source rows can still reach them. Any
     * disagreement -- a bound that truncates instead of floors, a negative
     * numerator, a row the band owns but the walk skipped -- is a byte difference,
     * and with 4-row bands it is a difference no other geometry here would produce.
     */
    {
        static const cgl_img_t *const all[] = {
            &IMG_RGB, &IMG_COV, &IMG_PAL, &IMG_MASK, &IMG_STRIP, &IMG_SOLID,
            &astro_img,
        };
        const int32_t n = (int32_t)(sizeof(all) / sizeof(all[0]));

        for (i = 0; i < n; i++)
        {
            int32_t bad;
            int32_t at;

            cgl_image_init(&s_im, "im", cgl_rect_wh(60, 40, 48, 48), C_INK, C_BG);
            cgl_image_set_img(&s_im, all[i]);
            cgl_image_fit(&s_im);

            fill_sentinel();
            draw_banded(&s_im.base);
            snap(s_a);

            fill_sentinel();
            draw_whole(&s_im.base);
            snap(s_b);

            bad = n_diff(s_a, s_b);
            at = first_diff(s_a, s_b);
            CHECK(bad == 0,
                  "format %u (%ux%u): %d pixel(s) differ between banded and whole-screen "
                  "drawing, first at %d,%d",
                  (unsigned)all[i]->fmt, (unsigned)all[i]->w, (unsigned)all[i]->h,
                  (int)bad, (int)((at >= 0) ? (at % FB_W) : -1),
                  (int)((at >= 0) ? (at / FB_W) : -1));
            if (bad != 0)
            {
                printf("       banded vs whole, first pixels: ");
                report_diffs(s_a, s_b, 6);
            }
            (void)at;
        }
        printf("     %d assets, %d bands each: byte identical\n", (int)n,
               (int)(FB_H / BAND));

        /* The same asset at scale 2 and 3, where the row bound has to round as
           well as floor -- a `scale` of 2 makes "which source row covers
           destination row 7" a different arithmetic from scale 1. */
        for (i = 1; i <= 3; i++)
        {
            int32_t bad;

            cgl_image_init(&s_im, "im", cgl_rect_wh(40, 20, 200, 140), C_INK, C_BG);
            cgl_image_set_img(&s_im, &astro_img);
            cgl_image_set_scale(&s_im, (uint8_t)i);

            fill_sentinel();
            draw_banded(&s_im.base);
            snap(s_a);
            fill_sentinel();
            draw_whole(&s_im.base);
            snap(s_b);
            bad = n_diff(s_a, s_b);
            CHECK(bad == 0, "scale %d: %d pixel(s) differ between banded and whole-screen",
                  (int)i, (int)bad);
        }
        printf("     and at scale 1, 2 and 3\n");
    }

    /* ----------------------------------------------------------------------- */
    printf("== 2) A sub-rectangle view keeps the parent's row stride ==\n");
    /* ----------------------------------------------------------------------- */
    /*
     * IMG_STRIP is 6 x 2 (three 2x2 cells). The view of cell 1 is 2 wide while the
     * table rows are still 6 wide. Reading a row by the **view's** width picks up
     * the left edge of cell 2 on the second row -- a two pixel shear, which at
     * 80 px looks like a picture and at 2 px looks exactly like this.
     */
    {
        cgl_img_t view;

        CHECK(cgl_img_sub(&IMG_STRIP, cgl_rect(2, 0, 3, 1), &view),
              "a cell inside the strip produces a view");
        CHECK(view.w == 2u, "the view is 2 wide, got %u", (unsigned)view.w);
        CHECK(view.h == 2u, "the view is 2 tall, got %u", (unsigned)view.h);
        CHECK(view.stride == 6u,
              "the view keeps the STRIP's stride of 6, got %u -- this field is what "
              "stops the shear",
              (unsigned)view.stride);
        CHECK(view.data == (STRIP + 4),
              "and the data pointer moved to the view's first pixel (%u bytes in, "
              "want 4)", (int)(view.data - STRIP));

        image_exact(&IMG_STRIP, 100, 50, C_INK); /* the whole strip, as a control */
        CHECK(PX(104, 51) == C_YEL,
              "control: cell 2's second row is yellow -- this is the pixel a "
              "width-indexed walk would wrongly put in the cell-1 view");

        fill_sentinel();
        cgl_canvas_init(&s_canvas, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);
        cgl_image_draw(&s_canvas, &view, 100, 50, 1u, C_INK);
        CHECK(PX(100, 50) == C_GRN, "view (0,0) is cell 1's (0,0)");
        CHECK(PX(101, 50) == C_GRN, "view (1,0) is cell 1's (1,0)");
        CHECK(PX(100, 51) == C_GRN,
              "view (0,1) is cell 1's SECOND row, not cell 2's");
        CHECK(PX(101, 51) == C_GRN, "view (1,1) too");

        /* A rectangle that hangs off the end is clamped, not refused. */
        CHECK(cgl_img_sub(&IMG_STRIP, cgl_rect(4, 0, 99, 1), &view),
              "a rectangle running off the end is clamped and accepted");
        CHECK(view.w == 2u, "the clamped view is the 2 columns that exist, got %u",
              (unsigned)view.w);
        CHECK(view.data == (STRIP + 8), "and its origin is the strip's last cell");

        /* MASK1's byte alignment, the one format that has a real restriction. */
        CHECK(cgl_img_sub(&IMG_MASK, cgl_rect_wh(8, 0, 4, 2), &view),
              "a byte-aligned MASK1 view is fine");
        CHECK(view.w == 4u && view.stride == 12u,
              "and it keeps the 12-column stride");
    }

    /* ----------------------------------------------------------------------- */
    printf("== 3) MASK1 and cgl_icon agree byte for byte ==\n");
    /* ----------------------------------------------------------------------- */
    /*
     * The two formats share a bit order by **convention** only: one documents it
     * in cgl_font.h and the other repeats it in cgl_image.h. A convention nobody
     * asserts is one that can drift, so it is asserted -- with zero tolerance -- by
     * running the same table through both rasterisers.
     */
    {
        cgl_icon_t ic;
        int32_t bad;
        int32_t at;

        fill_sentinel();
        cgl_icon_init(&ic, "ic", cgl_rect_wh(100, 50, 12, 2), C_INK, C_BG);
        cgl_icon_set_mask(&ic, &ICON12);
        draw_whole(&ic.base);
        snap(s_a);

        fill_sentinel();
        image_exact(&IMG_MASK, 100, 50, C_INK);
        snap(s_b);

        bad = n_diff(s_a, s_b);
        at = first_diff(s_a, s_b);
        CHECK(bad == 0,
              "the same mask through cgl_icon and cgl_image differs in %d pixel(s) "
              "(first at %d,%d) -- the shared bit order is not the shared bit order",
              (int)bad, (int)((at >= 0) ? (at % FB_W) : -1),
              (int)((at >= 0) ? (at / FB_W) : -1));

        /* And the asymmetry itself, so a mirrored rasteriser cannot pass by luck. */
        CHECK(PX(100, 50) == C_INK, "mask (0,0) is the frame's top-left pixel");
        CHECK(PX(111, 51) == C_INK, "mask (11,1) is the frame's bottom-right pixel");
        CHECK(PX(111, 50) == C_BG,
              "mask (11,0) is empty -- an x-mirrored mask would light it");
        CHECK(PX(100, 51) == C_BG,
              "mask (0,1) is empty -- a flipped row order would light it");
        CHECK(PX(108, 50) == C_BG, "and the middle of row 0");
        CHECK(PX(103, 51) == C_BG, "and the middle of row 1");
    }

    /* ----------------------------------------------------------------------- */
    printf("== 4) COV8 blends through the framework's one formula ==\n");
    /* ----------------------------------------------------------------------- */
    {
        image_exact(&IMG_COV, 60, 40, C_INK);

        CHECK(PX(60, 40) == C_INK, "coverage 255 is exactly the ink colour");
        CHECK(PX(61, 40) == cgl_color_blend_q8(C_BG, C_INK, 128u),
              "coverage 128 equals cgl_color_blend_q8(bg, ink, 128) EXACTLY: "
              "got %04X want %04X",
              (unsigned)PX(61, 40), (unsigned)cgl_color_blend_q8(C_BG, C_INK, 128u));
        CHECK(PX(62, 40) == C_BG, "coverage 0 leaves the background alone");
        CHECK(PX(60, 41) == C_BG, "an interior coverage 0 is a hole, not an edge");
        CHECK(PX(61, 41) == cgl_color_blend_q8(C_BG, C_INK, 64u),
              "coverage 64 equals the same formula with 64");
        CHECK(PX(62, 41) == C_INK, "and coverage 255 on the far corner is ink");

        /* A packed RGB565 word is never averaged as an integer here: the blend
           above is computed by the framework's one function and compared to the
           pixel with no tolerance, which is the only way that claim is checkable.
           The red -> green crossover is the case that catches it. */
        {
            const cgl_color_t a = CGL_RGB565(255, 0, 0);
            const cgl_color_t b = CGL_RGB565(0, 0, 255);
            const cgl_color_t mid = cgl_color_blend_q8(a, b, 128u);

            CHECK(((mid >> 5) & 0x3Fu) <= 1u,
                  "red -> blue at 128 gives a green channel of 0, not the borrow "
                  "from another field (got %u)", (unsigned)((mid >> 5) & 0x3Fu));
        }

        /* ink_alpha: the state cgl_canvas_arc() consults, and the reason COV8 is
           the format to reach for when an image has to fade.
           The expected value is spelled as the same arithmetic the rasteriser
           performs -- ((cov * alpha) >> 8) -- rather than as a hand-written 128,
           because 255 * 128 / 256 is 127 and a test that says 128 would be
           asserting a rounding it has not checked. */
        {
            cgl_canvas_t cc;
            const uint16_t a255 = (uint16_t)((255u * 128u) >> 8); /* = 127 */
            const uint16_t a128 = (uint16_t)((128u * 128u) >> 8); /* = 64  */

            cgl_canvas_init(&cc, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);
            cgl_canvas_set_ink_alpha(&cc, 128u);
            CHECK(cgl_canvas_get_ink_alpha(&cc) == 128u, "ink alpha round-trips");

            /* The destination has to be **known**, because a blend's result depends
               on what is under it: drawing over the sentinel would make the expected
               value depend on what the previous section happened to leave there. */
            fill_sentinel();
            cgl_canvas_fill_rect(&cc, cgl_rect_wh(120, 60, 3, 2), C_BG);
            cgl_image_draw(&cc, &IMG_COV, 120, 60, 1u, C_INK);
            CHECK(PX(120, 60) == cgl_color_blend_q8(C_BG, C_INK, a255),
                  "coverage 255 under ink alpha 128 becomes %u (got %04X want %04X)",
                  (unsigned)a255, (unsigned)PX(120, 60),
                  (unsigned)cgl_color_blend_q8(C_BG, C_INK, a255));
            CHECK(PX(121, 60) == cgl_color_blend_q8(C_BG, C_INK, a128),
                  "and coverage 128 under ink alpha 128 becomes %u (got %04X)",
                  (unsigned)a128, (unsigned)PX(121, 60));
            /* A solid pixel must NOT shortcut past the opacity: the store path is
               only for "what is left is fully opaque", and 127 is not. */
            cgl_canvas_set_ink_alpha(&cc, CGL_CANVAS_INK_OPAQUE);
        }
    }

    /* ----------------------------------------------------------------------- */
    printf("== 5) A colour key skips exactly one value and nothing else ==\n");
    /* ----------------------------------------------------------------------- */
    {
        /*
         * RGB3X2 row 0 is red, green, blue and row 1 is blue, yellow, green. The
         * fixture keys **the blue of row 0**, i.e. source pixel (2, 0) -- the one
         * that also happens to be the colour a naive reader would guess at, since
         * the row above it has a blue too and the two must be told apart.
         */
        image_exact(&IMG_RGB_KEY, 60, 40, C_INK);
        CHECK(PX(62, 40) == C_BG,
              "the keyed pixel shows the widget's background: a keyed pixel writes "
              "nothing at all, it does not write the key colour (got %04X)",
              (unsigned)PX(62, 40));
        CHECK(PX(60, 40) == C_RED, "its left neighbour is stored");
        CHECK(PX(61, 40) == C_GRN, "its right neighbour is stored");
        CHECK(PX(60, 41) == C_BG,
              "and the *other* blue -- the same colour, a different pixel -- is "
              "skipped too, because a colour key is a value and not a region "
              "(got %04X)", (unsigned)PX(60, 41));
        CHECK(PX(61, 41) == C_YEL, "the yellow is stored (got %04X)",
              (unsigned)PX(61, 41));
        /* 0x0700, not 0x07E0: spelled as the literal because "the green in the
           fixture" is two different greens and writing C_GRN for both of them is
           how the expectation went wrong the first time. */
        CHECK(PX(62, 41) == (cgl_color_t)0x0700,
              "and the last one is 0x0700 -- a different green from C_GRN's 0x07E0 "
              "(got %04X)", (unsigned)PX(62, 41));

        /* PAL8 keys on an INDEX, not a colour. */
        image_exact(&IMG_PAL, 60, 40, C_INK);
        CHECK(PX(60, 40) == C_BG, "PAL8 index 0 is the keyed hole");
        CHECK(PX(61, 40) == C_RED, "index 1 is the first palette entry (got %04X)",
              (unsigned)PX(61, 40));
        CHECK(PX(62, 40) == C_GRN, "index 2 the second (got %04X)",
              (unsigned)PX(62, 40));
        CHECK(PX(63, 40) == C_BLU, "index 3 the last (got %04X)",
              (unsigned)PX(63, 40));
    }

    /* ----------------------------------------------------------------------- */
    printf("== 6) Integer scale: exactly w*h*scale^2 of ink, in solid blocks ==\n");
    /* ----------------------------------------------------------------------- */
    {
        static const uint8_t scales[] = { 1u, 2u, 3u, 5u };
        uint32_t s;

        for (s = 0; s < (uint32_t)(sizeof(scales) / sizeof(scales[0])); s++)
        {
            const uint8_t k = scales[s];
            const int16_t side = (int16_t)(2 * k);

            cgl_image_init(&s_im, "im", cgl_rect_wh(60, 40, side, side), C_INK, C_BG);
            cgl_image_set_img(&s_im, &IMG_SOLID);
            cgl_image_set_scale(&s_im, k);
            cgl_image_fit(&s_im);

            fill_sentinel();
            draw_whole(&s_im.base);

            CHECK(count_of(C_INK) == (int32_t)((int32_t)side * side),
                  "scale %u: the ink area is exactly side^2 = %d, got %d",
                  (unsigned)k, (int)((int32_t)side * side), (int)count_of(C_INK));
            /* Block structure: the corners of the first block and the first pixel
               of the next block are all ink, i.e. no seam between blocks. */
            CHECK(PX(60, 40) == C_INK && PX(60 + k - 1, 40 + k - 1) == C_INK &&
                      PX(60 + k, 40) == C_INK && PX(60, 40 + k) == C_INK &&
                      PX(60 + side - 1, 40 + side - 1) == C_INK,
                  "scale %u: every source pixel is one solid k x k block", (unsigned)k);
            CHECK(cgl_rect_width(s_im.base.frame) == side &&
                      cgl_rect_height(s_im.base.frame) == side,
                  "scale %u: fit() made the frame exactly the picture (%dx%d)",
                  (unsigned)k, (int)cgl_rect_width(s_im.base.frame),
                  (int)cgl_rect_height(s_im.base.frame));
        }
    }

    /* ----------------------------------------------------------------------- */
    printf("== 7) Self-clearing, pan, clip, alignment, disabled ==\n");
    /* ----------------------------------------------------------------------- */
    {
        const cgl_rect_t f = cgl_rect_wh(60, 40, 24, 24);
        bool leaked = false;

        cgl_image_init(&s_im, "im", f, C_INK, C_BG);
        cgl_image_set_img(&s_im, &IMG_RGB); /* 3 x 2, centred in 24 x 24 */
        fill_sentinel();
        draw_whole(&s_im.base);

        /* Self-clearing: every pixel inside the frame is painted. The picture is
           centred, so the untouched corners are C_BG and not the sentinel -- that
           distinction is the whole point of "self-clearing". */
        for (i = 0; i < FB_H; i++)
        {
            int32_t x;
            for (x = 0; x < FB_W; x++)
            {
                if ((x >= f.x0) && (x <= f.x1) && (i >= f.y0) && (i <= f.y1) &&
                    untouched((int16_t)x, (int16_t)i))
                {
                    CHECK(false, "a sentinel survived inside the frame at %d,%d",
                          (int)x, (int)i);
                    leaked = true;
                    x = FB_W;
                    i = FB_H;
                }
            }
        }
        (void)leaked;
        CHECK(untouched(f.x0 - 1, f.y0), "nothing outside the frame was touched");
        CHECK(untouched(f.x1 + 1, f.y1 + 1), "including diagonally past the corner");

        /* The picture is centred: 24 wide, 3 wide, so it starts at 60 + 10. */
        CHECK(PX(70, 51) == C_RED,
              "a 3 px picture in a 24 px frame starts at x0 + 10 (got %04X)",
              (unsigned)PX(70, 51));
        CHECK(PX(69, 51) == C_BG,
              "and the column before it is background, not sentinel -- it is inside "
              "the frame, which is self-cleared (got %04X)", (unsigned)PX(69, 51));
        CHECK(untouched(59, 51), "while one column outside the frame is untouched");

        /* pan: the picture moves with the subtree, and only the picture. */
        fill_sentinel();
        cgl_widget_set_offset(&s_im.base, 10, 5);
        draw_whole(&s_im.base);
        CHECK(PX(70 + 10, 51 + 5) == C_RED, "a pan of (10,5) moved the picture by "
                                           "exactly that");
        cgl_widget_set_offset(&s_im.base, 0, 0);

        /* clip: the rasteriser honours it, which is what lets a list clip a row. */
        {
            cgl_canvas_t cc;

            fill_sentinel();
            cgl_canvas_init(&cc, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);
            cgl_canvas_set_clip(&cc, cgl_rect_wh(60, 40, 2, 2));
            cgl_image_draw(&cc, &IMG_RGB, 60, 40, 1u, C_INK);
            CHECK(PX(60, 40) == C_RED, "inside the clip the first pixel is stored");
            CHECK(untouched(62, 40), "and one pixel past it nothing is");
            CHECK(untouched(60, 42), "the clip cuts vertically too");

            /* A clip that misses the image entirely must not touch anything --
               the bound that a caller relies on to skip an off-screen row. */
            fill_sentinel();
            cgl_canvas_init(&cc, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);
            cgl_canvas_set_clip(&cc, cgl_rect_wh(200, 100, 10, 10));
            cgl_image_draw(&cc, &IMG_RGB, 60, 40, 1u, C_INK);
            CHECK(count_of(C_OUT) == (int32_t)(FB_W * FB_H),
                  "an image outside the clip window writes nothing at all");
        }

        /* Alignment, on a 6 x 2 picture in a 12 x 12 frame. */
        cgl_image_init(&s_im, "im", cgl_rect_wh(60, 40, 12, 12), C_INK, C_BG);
        cgl_image_set_img(&s_im, &IMG_STRIP);
        cgl_image_set_align(&s_im, CGL_ALIGN_LEFT);
        fill_sentinel();
        draw_whole(&s_im.base);
        CHECK(PX(60, 45) == C_RED, "LEFT puts the picture's x0 on the frame's x0 "
                                   "(it is always vertically centred)");

        cgl_image_set_align(&s_im, CGL_ALIGN_RIGHT);
        fill_sentinel();
        draw_whole(&s_im.base);
        /* The picture's **last** column lands on the frame's last column, which is
           its x0 + 5 -- not its x0. (The first version of this check looked at the
           picture's left edge and found a red where it expected a blue.) */
        CHECK(PX(60 + 12 - 1, 45) == C_BLU,
              "RIGHT puts its last column on the frame's last column (got %04X)",
              (unsigned)PX(60 + 12 - 1, 45));
        CHECK(PX(60 + 12 - 6, 45) == C_RED,
              "and its first column six to the left of that (got %04X)",
              (unsigned)PX(60 + 12 - 6, 45));

        cgl_image_set_align(&s_im, CGL_ALIGN_CENTER);
        fill_sentinel();
        draw_whole(&s_im.base);
        CHECK(PX(60 + 3, 45) == C_RED, "CENTER puts its left edge at x0 + the leftover "
                                       "half");

        /* The honest failure: a picture wider than its frame starts at the frame's
           left edge rather than being centred off it.
           It is also centred **vertically**, so a 6x2 picture in a 4x4 frame
           occupies rows 41..42 and row 40 is plain frame background -- which is
           what the first version of this check was looking at. */
        cgl_image_init(&s_im, "im", cgl_rect_wh(60, 40, 4, 4), C_INK, C_BG);
        cgl_image_set_img(&s_im, &IMG_STRIP); /* 6 wide into a 4 wide frame */
        fill_sentinel();
        draw_whole(&s_im.base);
        CHECK(PX(60, 41) == C_RED,
              "a too-wide picture starts at the frame's left edge (got %04X)",
              (unsigned)PX(60, 41));
        CHECK(PX(63, 41) == C_GRN,
              "and fills the frame's last column from the picture's 4th column "
              "(got %04X)", (unsigned)PX(63, 41));
        CHECK(untouched(64, 41),
              "the 5th column of the picture is cut by the walker's frame clip, "
              "not written off the side (got %04X)", (unsigned)PX(64, 41));
        CHECK(PX(60, 40) == C_BG,
              "and the row above the vertically centred picture is frame background "
              "(got %04X)", (unsigned)PX(60, 40));

        /* disabled is exactly the framework's own disabled mix, so "dimmed" means
           one thing across cgl_button / cgl_toggle / cgl_icon / cgl_image.
           It has to be checked on a **COV8** asset: `ink` is what the widget
           paints with, and RGB565 / PAL8 carry their own colour, so on those two
           the disabled state is correctly a no-op and asserting anything about
           it there would be asserting a bug. */
        {
            image_exact(&IMG_COV, 60, 40, C_INK);
            cgl_image_set_disabled(&s_im, true);
            fill_sentinel();
            draw_whole(&s_im.base);
            CHECK(PX(60, 40) == cgl_color_lerp_q8(C_INK, C_BG, 96u),
                  "disabled is lerp(ink, bg, 96) -- the same 96 cgl_icon uses "
                  "(got %04X want %04X)", (unsigned)PX(60, 40),
                  (unsigned)cgl_color_lerp_q8(C_INK, C_BG, 96u));
            CHECK(cgl_image_is_disabled(&s_im), "and it reads back as disabled");

            /* And on RGB565 it is *accepted* and simply has nothing to act on --
               which is a different claim, so it gets its own check. */
            image_exact(&IMG_RGB, 60, 40, C_INK);
            cgl_image_set_disabled(&s_im, true);
            fill_sentinel();
            draw_whole(&s_im.base);
            CHECK(PX(60, 40) == C_RED,
                  "on RGB565 the disabled mix is accepted and has no effect, "
                  "because that format paints its own colours");
            cgl_image_set_disabled(&s_im, false);
        }
    }

    /* ----------------------------------------------------------------------- */
    printf("== 8) Refusals are counted, not swallowed ==\n");
    /* ----------------------------------------------------------------------- */
    {
        const uint32_t img0 = cgl_image_rejected();
        const uint32_t sp0 = cgl_sprite_rejected();
        cgl_img_t view;

        /* Out-of-range scale is refused and the previous value stands. */
        cgl_image_init(&s_im, "im", cgl_rect_wh(60, 40, 24, 24), C_INK, C_BG);
        cgl_image_set_scale(&s_im, 2u);
        cgl_image_set_scale(&s_im, 0u);
        CHECK(cgl_image_get_scale(&s_im) == 2u, "scale 0 is refused and 2 stands");
        cgl_image_set_scale(&s_im, (uint8_t)(CGL_CFG_IMAGE_MAX_SCALE + 1));
        CHECK(cgl_image_get_scale(&s_im) == 2u, "so is one above the cap");
        cgl_image_set_scale(&s_im, (uint8_t)CGL_CFG_IMAGE_MAX_SCALE);
        CHECK(cgl_image_get_scale(&s_im) == (uint8_t)CGL_CFG_IMAGE_MAX_SCALE,
              "and the cap itself is accepted");
        CHECK(cgl_image_rejected() - img0 == 2u, "both scale refusals counted (%u)",
              (unsigned)(cgl_image_rejected() - img0));

        /* A setter that changes nothing does not report damage. */
        s_damage = 0u;
        cgl_image_set_scale(&s_im, (uint8_t)CGL_CFG_IMAGE_MAX_SCALE);
        cgl_image_set_colors(&s_im, C_INK, C_BG);
        cgl_image_set_img(&s_im, NULL);
        cgl_image_set_align(&s_im, CGL_ALIGN_CENTER);
        CHECK(s_damage == 0u, "setting the values already held reports no damage "
                               "(%u reported)", (unsigned)s_damage);
        s_damage = 0u;
        cgl_image_set_img(&s_im, &IMG_RGB);
        CHECK(s_damage == 1u, "and one that really changes reports exactly one");

        /* Sub-rectangles that cannot be expressed, and ones that can. */
        cgl_img_sub(&IMG_STRIP, cgl_rect_none(), &view);            /* empty   */
        cgl_img_sub(&IMG_STRIP, cgl_rect_wh(50, 50, 2, 2), &view);  /* outside */
        cgl_img_sub(&IMG_MASK, cgl_rect_wh(4, 0, 4, 2), &view);     /* unaligned */
        cgl_img_sub(NULL, cgl_rect_wh(0, 0, 1, 1), &view);          /* no source */
        cgl_img_sub(&IMG_STRIP, cgl_rect_wh(2, 0, 3, 1), &view);    /* fine     */
        cgl_img_sub(&IMG_MASK, cgl_rect_wh(8, 0, 4, 2), &view);     /* fine     */
        CHECK(cgl_image_rejected() - img0 == 6u,
              "four sub refusals on top of the two scale ones (now %u)",
              (unsigned)(cgl_image_rejected() - img0));

        /* The sprite refuses a cell size that does not divide the sheet, because
           1120/90 = 12 frames instead of 14 and the animation would then look like
           a working page playing the wrong number of them. */
        cgl_sprite_init(&s_sp, "sp", cgl_rect_wh(60, 40, 24, 24), C_INK, C_BG);
        cgl_sprite_set_sheet(&s_sp, &IMG_STRIP, 90u, 2u); /* 6 is not a multiple of 90 */
        CHECK(cgl_sprite_frames(&s_sp) == 0u, "a refused sheet leaves no frames");
        cgl_sprite_set_sheet(&s_sp, &IMG_STRIP, 0u, 2u);  /* zero cell  */
        cgl_sprite_set_sheet(&s_sp, NULL, 2u, 2u);        /* no sheet   */
        cgl_sprite_set_scale(&s_sp, 0u);
        CHECK(cgl_sprite_rejected() - sp0 == 4u,
              "all four sprite refusals counted (%u)",
              (unsigned)(cgl_sprite_rejected() - sp0));

        /* A primitive's own refusals are silent by design (the rule
           cgl_icon_draw_mask() documents) and must not touch the widget counter. */
        fill_sentinel();
        cgl_canvas_init(&s_canvas, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);
        cgl_image_draw(&s_canvas, NULL, 10, 10, 1u, C_INK);      /* no image  */
        cgl_image_draw(&s_canvas, &IMG_RGB, 10, 10, 0u, C_INK);  /* scale 0   */
        cgl_image_draw(&s_canvas, &IMG_NOPAL, 10, 10, 1u, C_INK);/* PAL8 no pal */
        cgl_image_draw(&s_canvas, &IMG_BADFMT, 10, 10, 1u, C_INK);/* fmt 99  */
        CHECK(count_of(C_OUT) == (int32_t)(FB_W * FB_H),
              "four primitive refusals draw absolutely nothing");
        CHECK(cgl_image_rejected() - img0 == 6u,
              "and none of them reached the widget counter (%u)",
              (unsigned)(cgl_image_rejected() - img0));
    }

    /* ----------------------------------------------------------------------- */
    printf("== 9) The sprite: derived count, exact cells, exact order ==\n");
    /* ----------------------------------------------------------------------- */
    {
        uint16_t seq[8];
        uint32_t k;

        cgl_sprite_init(&s_sp, "sp", cgl_rect_wh(60, 40, 8, 8), C_INK, C_BG);
        cgl_sprite_set_sheet(&s_sp, &IMG_STRIP, 2u, 2u);

        CHECK(cgl_sprite_frames(&s_sp) == 3u,
              "a 6x2 sheet of 2x2 cells is 3 frames, got %u",
              (unsigned)cgl_sprite_frames(&s_sp));
        CHECK(!cgl_rect_is_empty(cgl_sprite_cell(&s_sp, 0u)), "cell 0 exists");
        CHECK(cgl_sprite_cell(&s_sp, 0u).x0 == 0, "cell 0 starts at x = 0");
        CHECK(cgl_sprite_cell(&s_sp, 1u).x0 == 2, "cell 1 starts at x = 2");
        CHECK(cgl_sprite_cell(&s_sp, 2u).x0 == 4, "cell 2 starts at x = 4");
        CHECK(cgl_sprite_cell(&s_sp, 1u).y0 == 0, "a strip's cells are all on row 0");
        CHECK(cgl_sprite_cell(&s_sp, 99u).x0 == 4,
              "an index past the end clamps to the last cell, not a wild read");

        /* frame_ms == 0 makes the advance one step per update, so the sequence is
           checkable without a clock. That is what makes the widget testable at all,
           and it costs one comparison in update(). */
        cgl_sprite_set_frame_ms(&s_sp, 0u);
        cgl_sprite_set_frame(&s_sp, 0u);
        cgl_sprite_set_playing(&s_sp, true);
        for (k = 0; k < 7u; k++)
        {
            seq[k] = cgl_sprite_get_frame(&s_sp);
            cgl_widget_update_tree(&s_sp.base, 1u);
        }
        CHECK(seq[0] == 0u && seq[1] == 1u && seq[2] == 2u && seq[3] == 0u &&
                  seq[4] == 1u && seq[5] == 2u && seq[6] == 0u,
              "wrapping is 0,1,2,0,1,2,0 -- got %u,%u,%u,%u,%u,%u,%u",
              (unsigned)seq[0], (unsigned)seq[1], (unsigned)seq[2], (unsigned)seq[3],
              (unsigned)seq[4], (unsigned)seq[5], (unsigned)seq[6]);

        cgl_sprite_set_frame(&s_sp, 0u);
        cgl_sprite_set_pingpong(&s_sp, true);
        for (k = 0; k < 7u; k++)
        {
            seq[k] = cgl_sprite_get_frame(&s_sp);
            cgl_widget_update_tree(&s_sp.base, 1u);
        }
        CHECK(seq[0] == 0u && seq[1] == 1u && seq[2] == 2u && seq[3] == 1u &&
                  seq[4] == 0u && seq[5] == 1u && seq[6] == 2u,
              "ping-pong is 0,1,2,1,0,1,2 -- got %u,%u,%u,%u,%u,%u,%u",
              (unsigned)seq[0], (unsigned)seq[1], (unsigned)seq[2], (unsigned)seq[3],
              (unsigned)seq[4], (unsigned)seq[5], (unsigned)seq[6]);

        /* A stopped sprite does not move, whatever dt it is handed. */
        cgl_sprite_set_frame(&s_sp, 1u);
        cgl_sprite_set_playing(&s_sp, false);
        cgl_widget_update_tree(&s_sp.base, 10000u);
        CHECK(cgl_sprite_get_frame(&s_sp) == 1u,
              "a stopped sprite ignores dt entirely");

        /* A real dwell: 80 ms a frame, driven in 16 ms steps like the real clock. */
        cgl_sprite_set_frame(&s_sp, 0u);
        cgl_sprite_set_frame_ms(&s_sp, 80u);
        cgl_sprite_set_playing(&s_sp, true);
        cgl_widget_update_tree(&s_sp.base, 16u);
        cgl_widget_update_tree(&s_sp.base, 16u);
        cgl_widget_update_tree(&s_sp.base, 16u);
        cgl_widget_update_tree(&s_sp.base, 16u);
        cgl_widget_update_tree(&s_sp.base, 16u);
        CHECK(cgl_sprite_get_frame(&s_sp) == 1u,
              "5 x 16 ms = 80 ms is exactly one frame, got index %u",
              (unsigned)cgl_sprite_get_frame(&s_sp));
        cgl_widget_update_tree(&s_sp.base, 16u);
        CHECK(cgl_sprite_get_frame(&s_sp) == 1u,
              "and 96 ms is still one frame -- the remainder is carried, not dropped");

        /* And it really draws: frame 1 of the strip is pure green. */
        cgl_sprite_set_playing(&s_sp, false);
        cgl_sprite_set_frame(&s_sp, 1u);
        cgl_sprite_fit(&s_sp);
        CHECK(cgl_rect_width(s_sp.base.frame) == 2u &&
                  cgl_rect_height(s_sp.base.frame) == 2u,
              "fit() sized the frame to one cell, got %dx%d",
              (int)cgl_rect_width(s_sp.base.frame),
              (int)cgl_rect_height(s_sp.base.frame));
        fill_sentinel();
        draw_whole(&s_sp.base);
        CHECK(PX(s_sp.base.frame.x0, s_sp.base.frame.y0) == C_GRN,
              "frame 1 of the strip is green, and the view picked frame 1, not 0");
        cgl_sprite_set_frame(&s_sp, 2u);
        fill_sentinel();
        draw_whole(&s_sp.base);
        CHECK(PX(s_sp.base.frame.x0, s_sp.base.frame.y0) == C_BLU,
              "frame 2 starts blue -- the view's origin really moves");
    }

    /* ----------------------------------------------------------------------- */
    printf("== 10) A real baked asset: the 40x40 astronaut as COV8 ==\n");
    /* ----------------------------------------------------------------------- */
    /*
     * Sections 1-9 use fixtures this file wrote, so they cannot catch a
     * disagreement between **this rasteriser** and **the baker that feeds it**.
     * astro_asset.h is the actual output of tools/mkbmp.py on a real PNG, which
     * closes that loop: if the two ever disagree about what a byte means the
     * picture comes out visibly wrong rather than subtly wrong.
     */
    {
        int32_t ink = 0;
        int32_t mid = 0;
        int32_t bg = 0;

        CHECK(astro_img.fmt == CGL_IMG_COV8, "the baked asset is COV8");
        CHECK(astro_img.stride == astro_img.w,
              "and its stride equals its width, because it is not a view");
        CHECK(astro_img.bytes == (uint16_t)((uint32_t)astro_img.w * astro_img.h),
              "COV8 stores exactly one byte per pixel (%u bytes for %ux%u)",
              (unsigned)astro_img.bytes, (unsigned)astro_img.w, (unsigned)astro_img.h);
        CHECK(astro_img.has_key == 0u,
              "COV8 carries no colour key: its absence of ink IS its transparency");

        cgl_image_init(&s_im, "astro", cgl_rect_wh(20, 20, astro_img.w, astro_img.h),
                       C_INK, C_BG);
        cgl_image_set_img(&s_im, &astro_img);
        fill_sentinel();
        draw_whole(&s_im.base);

        /*
         * The drawing is a white-line-on-black astronaut, so the invariant that
         * matters here is the opposite of "every pixel is ink": the dark background
         * must come through as background, not as black ink.
         *
         * And the claim about *how much* ink is the interesting one, because it is
         * not what a first reading suggests. This asset was baked with `--scale 2`
         * (an 80x80 source box-averaged down to 40x40) and the brightest coverage
         * byte in the whole table is **251, not 255**: a two pixel wide white line
         * box-averaged over 2x2 blocks never fills one of them completely. So no
         * pixel is pure ink, and that is a property of the *art and the downscale*,
         * not a defect in the rasteriser. Asserting it is worth far more than the
         * "some pixels are pure ink" that the first version of this test wanted:
         * it says out loud what baking line art at half size costs, and it would
         * catch a baker that started clamping coverage up to 255.
         */
        {
            uint8_t max_cov = 0;
            int32_t max_i = 0;

            for (i = 0; i < (int32_t)(astro_img.w * astro_img.h); i++)
            {
                const cgl_color_t p =
                    s_fb[((int32_t)(20 + (i / (int32_t)astro_img.w)) * FB_W) + 20 +
                         (i % (int32_t)astro_img.w)];
                if (p == C_INK)
                {
                    ink++;
                }
                else if (p == C_BG)
                {
                    bg++;
                }
                else
                {
                    mid++;
                }
                if (astro_img.data[i] > max_cov)
                {
                    max_cov = astro_img.data[i];
                    max_i = i; /* located, not guessed: a guessed coordinate here
                                 * is how the first version of this check ended up
                                 * asserting on a background pixel */
                }
            }
            CHECK(bg > (int32_t)(astro_img.w * astro_img.h) / 2,
                  "most pixels are background: the drawing's black stays clear, so "
                  "the sprite is genuinely transparent (got %d of %d)",
                  (int)bg, (int)(astro_img.w * astro_img.h));
            CHECK(mid > 0,
                  "and there are blended edge pixels, i.e. the coverage values "
                  "really are being used as coverage (got %d)", (int)mid);
            CHECK(ink == 0,
                  "no pixel is pure ink, because a 2x2 box average of a thin white "
                  "line never fills a block (got %d pure-ink pixels)", (int)ink);
            CHECK(max_cov == 251u,
                  "the brightest coverage byte in the table is 251 -- if this "
                  "changes, the baker's downscaling changed and the pictures on "
                  "both demo boards change with it (got %u)", (unsigned)max_cov);

            /* The brightest pixel really is close to the ink, which is what makes
               the sprite read as a drawing rather than as a smudge. */
            {
                const int16_t bx = (int16_t)(20 + (max_i % (int32_t)astro_img.w));
                const int16_t by = (int16_t)(20 + (max_i / (int32_t)astro_img.w));

                CHECK(PX(bx, by) == cgl_color_blend_q8(C_BG, C_INK, max_cov),
                      "the brightest pixel (%d,%d) is exactly blend(bg, ink, 251) "
                      "(got %04X want %04X)", (int)bx, (int)by, (unsigned)PX(bx, by),
                      (unsigned)cgl_color_blend_q8(C_BG, C_INK, max_cov));
            }
            CHECK(ink + mid + bg == (int32_t)(astro_img.w * astro_img.h),
                  "every pixel of the frame is accounted for");
            printf("     %d ink / %d blended / %d background out of %d, "
                   "brightest coverage %u\n",
                   (int)ink, (int)mid, (int)bg, (int)(astro_img.w * astro_img.h),
                   (unsigned)max_cov);
        }
    }

    /* ----------------------------------------------------------------------- */
    /* dump: all four formats plus the sprite, so the picture shows every path    */
    /* ----------------------------------------------------------------------- */
    {
        cgl_sprite_t sp;

        fill_sentinel();
        cgl_canvas_init(&s_canvas, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);

        /* The astronaut at 1x, 2x, disabled and in a second tint. */
        cgl_image_init(&s_im, "a", cgl_rect_wh(10, 14, astro_img.w, astro_img.h),
                       C_INK, C_BG);
        cgl_image_set_img(&s_im, &astro_img);
        cgl_widget_draw_tree(&s_im.base, &s_canvas);

        cgl_image_init(&s_im, "b", cgl_rect_wh(56, 8, 80, 80), CGL_COLOR_CYAN, C_BG);
        cgl_image_set_img(&s_im, &astro_img);
        cgl_image_set_scale(&s_im, 2u);
        cgl_widget_draw_tree(&s_im.base, &s_canvas);

        cgl_image_init(&s_im, "c", cgl_rect_wh(146, 14, astro_img.w, astro_img.h),
                       C_INK, C_BG);
        cgl_image_set_img(&s_im, &astro_img);
        cgl_image_set_disabled(&s_im, true);
        cgl_widget_draw_tree(&s_im.base, &s_canvas);

        cgl_image_init(&s_im, "d", cgl_rect_wh(194, 14, astro_img.w, astro_img.h),
                       CGL_COLOR_MAGENTA, C_BG);
        cgl_image_set_img(&s_im, &astro_img);
        cgl_widget_draw_tree(&s_im.base, &s_canvas);

        /* The three formats that are not the astronaut, at their natural size. */
        cgl_image_init(&s_im, "e", cgl_rect_wh(246, 20, 12, 2), C_INK, C_BG);
        cgl_image_set_img(&s_im, &IMG_MASK);
        cgl_widget_draw_tree(&s_im.base, &s_canvas);

        cgl_image_init(&s_im, "f", cgl_rect_wh(246, 30, 4, 1), C_INK, C_BG);
        cgl_image_set_img(&s_im, &IMG_PAL);
        cgl_widget_draw_tree(&s_im.base, &s_canvas);

        cgl_image_init(&s_im, "g", cgl_rect_wh(246, 40, 3, 2), C_INK, C_BG);
        cgl_image_set_img(&s_im, &IMG_RGB);
        cgl_widget_draw_tree(&s_im.base, &s_canvas);

        /* The strip whole, and cell 2 of it on its own -- the two halves of the
           stride claim, side by side in one picture. */
        cgl_image_init(&s_im, "h", cgl_rect_wh(10, 100, 6, 2), C_INK, C_BG);
        cgl_image_set_img(&s_im, &IMG_STRIP);
        cgl_widget_draw_tree(&s_im.base, &s_canvas);

        cgl_sprite_init(&sp, "sp", cgl_rect_wh(40, 100, 2, 2), C_INK, C_BG);
        cgl_sprite_set_sheet(&sp, &IMG_STRIP, 2u, 2u);
        cgl_sprite_set_frame(&sp, 2u);
        cgl_widget_draw_tree(&sp.base, &s_canvas);

        /* A row of the strip scaled 6x, to see the integer blocks. */
        cgl_image_init(&s_im, "i", cgl_rect_wh(60, 96, 36, 12), C_INK, C_BG);
        cgl_image_set_img(&s_im, &IMG_STRIP);
        cgl_image_set_scale(&s_im, 6u);
        cgl_widget_draw_tree(&s_im.base, &s_canvas);

        img_dump_ppm("build/image_test.ppm", 0, s_fb, FB_W, FB_H);
        img_dump_bmp("build/image_test.bmp", 0, s_fb, FB_W, FB_H);
        printf("     wrote build/image_test.ppm / .bmp\n");
    }

    printf("\n%s (%d failing check(s))\n", (s_fails == 0) ? "PASS" : "FAIL", s_fails);
    return (s_fails == 0) ? 0 : 1;
}