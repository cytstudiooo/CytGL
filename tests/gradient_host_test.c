// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    gradient_host_test.c
  * @brief   Pixel-level spec of the colour ramps (src/core/cgl_gradient.c).
  *
  *  A gradient is arithmetic, and arithmetic is exactly what a picture cannot
  *  settle: "that looks like a smooth ramp" is true of a ramp that is off by a
  *  pixel at the ends, of one that never actually reaches the far colour, and
  *  of one that silently ignores its clip window. So the things measured here
  *  are the ones a screenshot would wave through:
  *
  *   1. **The end points are exact.** A ramp that reaches 254/256 of the way is
  *      a different colour at the far edge and nobody can see it. Both
  *      directions, both shapes.
  *   2. **It is monotone.** Not "smooth" -- non-decreasing per channel, which
  *      is what rules out an accumulator that drifts or wraps.
  *   3. **The fast path and the slow path agree.** The two-stop ramp at 0/256
  *      takes a division-free route and every other table divides; both have to
  *      land on the same colour.
  *   4. **Pan and clip are honoured.** The row-pointer path hand-rolls both (the
  *      only way a per-pixel walk can be fast at all), so it is the part most
  *      likely to be wrong, and it is the part a picture would hide: a pixel
  *      written outside the clip window shows up on the target as "a stray line
  *      that appears during one page transition".
  *   5. **A radial ramp is a circle**, not a rectangle with soft edges: nothing
  *      outside the radius is touched and the centre is the inner colour.
 *   6. **Degenerate input does not divide by zero**: a one-pixel-wide
 *      rectangle and a radius of 0.
 *   7. **The dither does three things and only three**: leaves a flat fill
 *      bit-identical, collapses the flat runs a quantised ramp stacks up, and
 *      averages back to the exact colour over a 4x4 tile.
 *   8. **A band is not observable.** The threshold is a function of the absolute
 *      screen pixel, so painting the ramp as 43 four-row bands -- the way the
 *      display layer really does it -- has to produce the same *bytes* as
 *      painting it as one 172-row canvas. This is the assertion that catches a
 *      dither re-anchored to the band, or to the buffer: one that looks perfect
 *      in every single-band test and shows up on hardware as a 1 px seam every
 *      four rows.
 *   9. **Dithering is bounded per pixel.** A pixel may be moved one level and
 *      only upwards, never two, never below its truncated value -- which is what
 *      rules out a speckle and a hue flip, and is the observable form of "the
 *      bias is added before the shift, so nothing can overflow".
 *  10. **A row's *average* must not depend on the row's phase.** A vertical ramp
 *      gives every pixel of a row the same colour, so the four x-phases of a row
 *      are the four entries of one table row: whatever that row sums to *is* the
 *      row's average brightness. A table whose rows are not balanced therefore
 *      lays a period-4 sawtooth on the row average -- fine horizontal striping
 *      that no per-pixel and no per-tile check can see, because every one of
 *      those rows is locally right. Section 11 measures it.
 *
 *  How it renders
 *  --------------
 *  One full-screen buffer bound as a **single band** canvas, prefilled with a
 *  sentinel colour that no ramp colour equals -- which is also how "the ramp
 *  stayed inside its rectangle" is checked. Section 10 is the exception: it
 *  binds the same buffer the way `cgl_display_present()` does, as bands. The
 *  gallery is written out as build/gradient_test.ppm/.bmp and the ramp that
 *  showed the striping as build/gradient_sky.ppm/.bmp.
 *
 *  Build & run
  *  -----------
  *      cmake -B build/host -DCYTGL_BUILD_TESTS=ON
  *      cmake --build build/host
  *      ctest --test-dir build/host -R gradient_test --output-on-failure
  ******************************************************************************
  */
#include <stdio.h>

#include <cytgl/cgl_gradient.h>
#include <cytgl/cgl_math.h>
#include <cytgl/cytgl_config.h>
#include "test_image_out.h"

#define FB_W CGL_CFG_SCREEN_W
#define FB_H CGL_CFG_SCREEN_H

#define PX(x, y) s_fb[((int32_t)(y) * (int32_t)FB_W) + (int32_t)(x)]

#define C_A CGL_RGB565(0, 0, 0)         /* ramp start: black   */
#define C_B CGL_RGB565(248, 248, 248)   /* ramp end:   white   */
#define C_OUT CGL_RGB565(0, 255, 0)     /* sentinel: "nothing was drawn here" */

static cgl_color_t s_fb[FB_W * FB_H];
/** The reference render of section 10: the same ramp, but as one whole-screen band. */
static cgl_color_t s_ref[FB_W * FB_H];
/** The per-row channel average of section 11, in 1/256 of an RGB565 level. */
static int32_t s_rowavg[FB_H];
static cgl_canvas_t s_canvas;

static int s_fails = 0;

#define CHECK(cond, ...)                                \
    do                                                  \
    {                                                   \
        if (!(cond))                                    \
        {                                               \
            s_fails++;                                  \
            printf("  FAIL: ");                         \
            printf(__VA_ARGS__);                        \
            printf("   [%s:%d]\n", __FILE__, __LINE__); \
        }                                               \
    } while (0)

/* -------------------------------------------------------------------------- */
/* harness                                                                    */
/* -------------------------------------------------------------------------- */

static void scene_begin(void)
{
    int32_t i;

    for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
    {
        s_fb[i] = C_OUT;
    }
}

static void canvas_begin(void)
{
    cgl_canvas_init(&s_canvas, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);
}

/** One channel out of an RGB565 pixel, 0..31 / 0..63. */
static int chan(cgl_color_t c, int which)
{
    switch (which)
    {
    case 0:
        return (int)((c >> 11) & 0x1Fu);
    case 1:
        return (int)((c >> 5) & 0x3Fu);
    default:
        return (int)(c & 0x1Fu);
    }
}

/**
 * Mean of one channel over the 4x4 tile whose top-left corner is (x, y),
 * rounded to nearest.
 *
 * The dither is ordered at exactly this scale -- it trades one level of
 * per-pixel accuracy for the neighbourhood average being right -- so the tile
 * mean is the quantity a ramp's *shape* is asserted on. Per-pixel assertions
 * below keep a one-level tolerance for the same reason.
 */
static int tile_mean(int16_t x, int16_t y, int which)
{
    int sum = 0;
    int16_t i;
    int16_t j;

    for (i = 0; i < 4; i++)
    {
        for (j = 0; j < 4; j++)
        {
            sum += chan(PX((int16_t)(x + j), (int16_t)(y + i)), which);
        }
    }
    return (sum + 8) / 16;
}

/* -------------------------------------------------------------------------- */
/* 1. cgl_color_lerp_q8: the end points                                       */
/* -------------------------------------------------------------------------- */

static void test_lerp(void)
{
    CHECK(cgl_color_lerp_q8(C_A, C_B, 0u) == C_A,
          "lerp t=0 must be exactly a (0x%04X)", (unsigned)cgl_color_lerp_q8(C_A, C_B, 0u));
    CHECK(cgl_color_lerp_q8(C_A, C_B, 256u) == C_B,
          "lerp t=256 must be exactly b (0x%04X)", (unsigned)cgl_color_lerp_q8(C_A, C_B, 256u));
    /* Half way up a 6-bit green channel (0 -> 63) is 31 or 32; what matters is
       that it is *between* the ends and not past either one. */
    {
        cgl_color_t mid = cgl_color_lerp_q8(C_A, C_B, 128u);
        CHECK(chan(mid, 1) >= 30 && chan(mid, 1) <= 33,
              "lerp t=128 green channel %d, want ~31", chan(mid, 1));
    }
    CHECK(cgl_color_lerp_q8(C_B, C_B, 77u) == C_B, "lerp of two equal colours is that colour");
}

/* -------------------------------------------------------------------------- */
/* 2. descriptor: stops, sampling, rejection                                  */
/* -------------------------------------------------------------------------- */

static void test_descriptor(void)
{
    cgl_gradient_t g;
    uint32_t dropped0 = cgl_gradient_stops_dropped();

    cgl_gradient_init(&g, CGL_GRAD_V);
    cgl_gradient_set2(&g, C_A, C_B);

    CHECK(cgl_gradient_at(&g, 0u) == C_A, "two-stop ramp at 0 must be a");
    CHECK(cgl_gradient_at(&g, 256u) == C_B, "two-stop ramp at 256 must be b");

    /* A three-stop ramp: a -> mid -> b, with the middle stop off-centre. */
    cgl_gradient_init(&g, CGL_GRAD_V);
    CHECK(cgl_gradient_add_stop(&g, 0u, C_A), "first stop accepted");
    CHECK(cgl_gradient_add_stop(&g, 64u, CGL_RGB565(255, 0, 0)), "second stop accepted");
    CHECK(cgl_gradient_add_stop(&g, 256u, C_B), "third stop accepted");
    CHECK(!cgl_gradient_add_stop(&g, 32u, CGL_RGB565(0, 0, 255)),
          "a stop that goes backwards must be rejected");
    CHECK(cgl_gradient_stops_dropped() == (dropped0 + 1u),
          "the backwards stop must be counted (got %lu, want %lu)",
          (unsigned long)cgl_gradient_stops_dropped(), (unsigned long)(dropped0 + 1u));

    /* Sampling: at 64 it is exactly the middle stop, and past the last stop it
       stays there (a ramp is sampled, never extrapolated). */
    CHECK(cgl_gradient_at(&g, 64u) == CGL_RGB565(255, 0, 0),
          "at a stop the colour is that stop (0x%04X)", (unsigned)cgl_gradient_at(&g, 64u));
    CHECK(cgl_gradient_at(&g, 512u) == C_B, "past the last stop the ramp holds");
    CHECK(cgl_gradient_at(&g, 0u) == C_A, "before the first stop the ramp holds");

    /* The table cannot grow past CGL_CFG_GRADIENT_STOPS. */
    {
        cgl_gradient_t small;
        uint8_t i;
        uint32_t before = cgl_gradient_stops_dropped();

        cgl_gradient_init(&small, CGL_GRAD_H);
        for (i = 0u; i < (uint8_t)(CGL_CFG_GRADIENT_STOPS + 2u); i++)
        {
            (void)cgl_gradient_add_stop(&small, (uint16_t)(i * 8u), C_A);
        }
        CHECK(small.count == (uint8_t)CGL_CFG_GRADIENT_STOPS,
              "the table is capped at CGL_CFG_GRADIENT_STOPS (got %u)", (unsigned)small.count);
        CHECK(cgl_gradient_stops_dropped() == (before + 2u),
              "two overflowing stops must both be counted");
    }
}

/* -------------------------------------------------------------------------- */
/* 3. linear ramp, vertical                                                   */
/* -------------------------------------------------------------------------- */

static void test_rect_vertical(void)
{
    cgl_rect_t r = cgl_rect_wh(20, 10, 60, 40);
    int16_t y;
    int16_t x;

    scene_begin();
    canvas_begin();
    cgl_canvas_fill_rect_gradient(&s_canvas, r, C_A, C_B, CGL_GRAD_V);

    CHECK(PX(r.x0, r.y0) == C_A, "the first row must be exactly the near colour");
    CHECK(PX(r.x1, r.y1) == C_B, "the last row must be exactly the far colour");

    /* Monotone in every channel, top to bottom -- on the 4x4 tile mean, which
       is the scale the ordered dither works at and the scale the eye
       integrates. A *pixel* may sit one level below the row above it (that mix
       is what replaces the hard step between two quantisation levels); the
       neighbourhood it belongs to may not go backwards. */
    for (y = r.y0; y + 7 < r.y1; y += 4)
    {
        int k;
        for (k = 0; k < 3; k++)
        {
            CHECK(tile_mean(r.x0, (int16_t)(y + 4), k) >= tile_mean(r.x0, y, k),
                  "vertical ramp not monotone (tile at row %d chan %d)", (int)y, k);
        }
    }
    for (y = r.y0; y < r.y1; y++)
    {
        int k;
        for (k = 0; k < 3; k++)
        {
            CHECK(chan(PX(r.x0, y + 1), k) >= chan(PX(r.x0, y), k) - 1,
                  "vertical ramp dips more than one level (row %d chan %d)", (int)y, k);
        }
    }
    /* Constant along a row, to one level -- one level is the x phase of the
       dither, and varying the threshold along x is the whole point of it. */
    for (x = r.x0; x <= r.x1; x++)
    {
        int k;
        for (k = 0; k < 3; k++)
        {
            int a = chan(PX(x, r.y0 + 7), k);
            int b = chan(PX(r.x0, r.y0 + 7), k);

            CHECK((a >= b - 1) && (b >= a - 1),
                  "a vertical ramp varies more than one level along a row (x=%d chan %d)",
                  (int)x, k);
        }
    }
    /* Nothing outside the rectangle. */
    CHECK(PX(r.x0 - 1, r.y0 + 5) == C_OUT, "a vertical ramp must stay inside its rectangle (left)");
    CHECK(PX(r.x1 + 1, r.y0 + 5) == C_OUT, "a vertical ramp must stay inside its rectangle (right)");
    CHECK(PX(r.x0 + 5, r.y1 + 1) == C_OUT, "a vertical ramp must stay inside its rectangle (below)");
}

/* -------------------------------------------------------------------------- */
/* 4. linear ramp, horizontal: the incremental walk                           */
/* -------------------------------------------------------------------------- */

static void test_rect_horizontal(void)
{
    cgl_rect_t r = cgl_rect_wh(20, 60, 100, 30);
    int16_t x;
    int16_t y;

    scene_begin();
    canvas_begin();
    cgl_canvas_fill_rect_gradient(&s_canvas, r, C_A, C_B, CGL_GRAD_H);

    CHECK(PX(r.x0, r.y0) == C_A, "the first column must be exactly the near colour");
    CHECK(PX(r.x1, r.y1) == C_B, "the last column must be exactly the far colour");

    /* Monotone left to right, on the 4x4 tile mean (see test_rect_vertical)
       and to one level per pixel. */
    for (x = r.x0; x + 7 < r.x1; x += 4)
    {
        int k;
        for (k = 0; k < 3; k++)
        {
            CHECK(tile_mean((int16_t)(x + 4), r.y0, k) >= tile_mean((int16_t)x, r.y0, k),
                  "horizontal ramp not monotone (tile at col %d chan %d)", (int)x, k);
        }
    }
    for (x = r.x0; x < r.x1; x++)
    {
        int k;
        for (k = 0; k < 3; k++)
        {
            CHECK(chan(PX(x + 1, r.y0), k) >= chan(PX(x, r.y0), k) - 1,
                  "horizontal ramp dips more than one level (col %d chan %d)", (int)x, k);
        }
    }
    /* Constant down a column, to one level (the y phase of the dither). */
    for (y = r.y0; y <= r.y1; y++)
    {
        int k;
        for (k = 0; k < 3; k++)
        {
            int a = chan(PX(r.x0 + 13, y), k);
            int b = chan(PX(r.x0 + 13, r.y0), k);

            CHECK((a >= b - 1) && (b >= a - 1),
                  "a horizontal ramp varies more than one level down a column (y=%d chan %d)",
                  (int)y, k);
        }
    }
    CHECK(PX(r.x0 - 1, r.y0 + 5) == C_OUT, "a horizontal ramp must stay inside its rectangle");
    CHECK(PX(r.x1 + 1, r.y0 + 5) == C_OUT, "a horizontal ramp must stay inside its rectangle");

    /* A one-pixel-wide rectangle cannot have a span of 0 in it. */
    scene_begin();
    canvas_begin();
    cgl_canvas_fill_rect_gradient(&s_canvas, cgl_rect_wh(30, 30, 1, 10), C_A, C_B, CGL_GRAD_H);
    CHECK(PX(30, 35) == C_A, "a 1 px wide ramp draws the near colour, it does not divide by zero");

    scene_begin();
    canvas_begin();
    cgl_canvas_fill_rect_gradient(&s_canvas, cgl_rect_wh(30, 30, 10, 1), C_A, C_B, CGL_GRAD_V);
    CHECK(PX(35, 30) == C_A, "a 1 px tall ramp draws the near colour, it does not divide by zero");
}

/* -------------------------------------------------------------------------- */
/* 5. the division-free path and the dividing path must agree                 */
/* -------------------------------------------------------------------------- */

/**
 * The horizontal walk is an **incremental accumulator** (one division per
 * rectangle) while the vertical one calls `cgl_math_frac_q8()` per row, and the
 * file comment promises the two agree to within one LSB. This is that promise,
 * measured: the pixels a horizontal ramp actually wrote are compared against
 * the exact fraction at the same column.
 *
 * It is the assertion that catches an accumulator whose step is truncated the
 * wrong way -- the ramp still looks smooth, it just drifts towards the far
 * colour and lands one or two LSB past it at the right-hand edge.
 */
static void test_two_paths_agree(void)
{
    cgl_gradient_t g;
    cgl_rect_t r = cgl_rect_wh(4, 120, 120, 6);
    int16_t x;
    int worst = 0;

    cgl_gradient_init(&g, CGL_GRAD_H);
    cgl_gradient_set2(&g, C_A, C_B);

    scene_begin();
    canvas_begin();
    cgl_canvas_fill_rect_gradient_stops(&s_canvas, r, &g);

    for (x = r.x0; x <= r.x1; x++)
    {
        cgl_color_t written = PX(x, r.y0);
        cgl_color_t exact = cgl_gradient_at(&g, cgl_math_frac_q8(x, r.x0, r.x1));
        int k;

        for (k = 0; k < 3; k++)
        {
            int d = chan(written, k) - chan(exact, k);

            if (d < 0)
            {
                d = -d;
            }
            if (d > worst)
            {
                worst = d;
            }
        }
    }
    CHECK(worst <= 1, "the incremental walk drifts %d LSB from the exact fraction", worst);
}

/* -------------------------------------------------------------------------- */
/* 6. pan and clip                                                            */
/* -------------------------------------------------------------------------- */

static void test_pan_and_clip(void)
{
    cgl_rect_t r = cgl_rect_wh(10, 10, 80, 20);
    cgl_point_t pan;
    int16_t x;

    /* Pan: the same rectangle drawn with a pan of (40, 40) must land 40 px
       down-right, in both directions (the row-pointer path and the hline path
       take the pan through completely different code). */
    scene_begin();
    canvas_begin();
    pan.x = 40;
    pan.y = 40;
    cgl_canvas_set_pan(&s_canvas, pan);
    cgl_canvas_fill_rect_gradient(&s_canvas, r, C_A, C_B, CGL_GRAD_H);
    CHECK(PX(r.x0 + 40, r.y0 + 40) == C_A, "horizontal ramp must honour pan (near end)");
    CHECK(PX(r.x1 + 40, r.y1 + 40) == C_B, "horizontal ramp must honour pan (far end)");
    CHECK(PX(r.x0, r.y0) == C_OUT, "with a pan the ramp must not be drawn untranslated");

    scene_begin();
    canvas_begin();
    cgl_canvas_set_pan(&s_canvas, pan);
    cgl_canvas_fill_rect_gradient(&s_canvas, r, C_A, C_B, CGL_GRAD_V);
    CHECK(PX(r.x0 + 40, r.y0 + 40) == C_A, "vertical ramp must honour pan (near end)");
    CHECK(PX(r.x1 + 40, r.y1 + 40) == C_B, "vertical ramp must honour pan (far end)");

    /* Clip: the right half of the rectangle is cut off, so the pixels past the
       window must be untouched -- this is the assertion the row-pointer path
       would fail if it forgot the horizontal clamp. */
    scene_begin();
    canvas_begin();
    cgl_canvas_set_clip(&s_canvas, cgl_rect(0, 0, r.x0 + 20, FB_H - 1));
    cgl_canvas_fill_rect_gradient(&s_canvas, r, C_A, C_B, CGL_GRAD_H);
    CHECK(PX(r.x0 + 20, r.y0 + 5) != C_OUT, "inside the clip window the ramp is drawn");
    for (x = r.x0 + 21; x <= r.x1; x++)
    {
        CHECK(PX(x, r.y0 + 5) == C_OUT, "past the clip window nothing may be written (x=%d)", (int)x);
    }
    cgl_canvas_reset_clip(&s_canvas);
}

/* -------------------------------------------------------------------------- */
/* 7. radial                                                                  */
/* -------------------------------------------------------------------------- */

static void test_disc(void)
{
    int16_t cx = 160;
    int16_t cy = 100;
    int16_t rad = 30;

    scene_begin();
    canvas_begin();
    cgl_canvas_disc_gradient(&s_canvas, cx, cy, rad, C_A, C_B);

    CHECK(PX(cx, cy) == C_A, "the centre of a radial ramp is the inner colour");
    /* The rim: the pixel `rad` away along +x is on the circle. */
    CHECK(chan(PX(cx + (int16_t)(rad - 1), cy), 0) >= chan(PX(cx, cy), 0),
          "a radial ramp grows outwards");
    /* Outside the circle: nothing. */
    CHECK(PX(cx + rad + 2, cy) == C_OUT, "a radial ramp must not write outside its radius");
    CHECK(PX(cx + rad, cy + rad) == C_OUT, "a radial ramp must not write into the corners");
    /* It is a circle: the four cardinal points at the same distance agree. */
    {
        int16_t d = (int16_t)(rad / 2);
        cgl_color_t e = PX(cx + d, cy);
        cgl_color_t n = PX(cx, cy - d);

        CHECK(e == n, "the same distance from the centre is the same colour (east 0x%04X, north 0x%04X)",
              (unsigned)e, (unsigned)n);
    }
    /* Degenerate radius: one pixel, no division by zero. */
    scene_begin();
    canvas_begin();
    cgl_canvas_disc_gradient(&s_canvas, 50, 50, 0, C_A, C_B);
    CHECK(PX(50, 50) == C_A, "radius 0 draws one pixel in the inner colour");
    CHECK(PX(51, 50) == C_OUT, "radius 0 draws exactly one pixel");
}

/* -------------------------------------------------------------------------- */
/* 8. multi-stop rasterisation + the gallery                                  */
/* -------------------------------------------------------------------------- */

static void test_stops_and_gallery(void)
{
    cgl_gradient_t fire;

    cgl_gradient_init(&fire, CGL_GRAD_V);
    (void)cgl_gradient_add_stop(&fire, 0u, CGL_RGB565(255, 255, 64));
    (void)cgl_gradient_add_stop(&fire, 96u, CGL_RGB565(255, 128, 0));
    (void)cgl_gradient_add_stop(&fire, 192u, CGL_RGB565(176, 32, 0));
    (void)cgl_gradient_add_stop(&fire, 256u, CGL_RGB565(24, 8, 8));

    scene_begin();
    canvas_begin();

    /* The gallery: everything this file asserted, in one picture. */
    cgl_canvas_fill_rect_gradient(&s_canvas, cgl_rect_wh(8, 8, 140, 20), C_A, C_B, CGL_GRAD_H);
    cgl_canvas_fill_rect_gradient(&s_canvas, cgl_rect_wh(8, 32, 140, 20), C_A, C_B, CGL_GRAD_V);
    cgl_canvas_fill_rect_gradient_stops(&s_canvas, cgl_rect_wh(8, 56, 140, 40), &fire);
    cgl_canvas_disc_gradient(&s_canvas, 220, 30, 26, C_B, C_A);
    cgl_canvas_disc_gradient_stops(&s_canvas, 220, 90, 26, &fire);
    cgl_canvas_fill_rect_gradient(&s_canvas, cgl_rect_wh(160, 130, 150, 30),
                                  CGL_RGB565(24, 48, 96), CGL_RGB565(120, 200, 255), CGL_GRAD_H);

    /* A multi-stop ramp really reaches its last stop at the far edge. */
    {
        cgl_rect_t r = cgl_rect_wh(8, 56, 140, 40);
        CHECK(PX(r.x0 + 5, r.y1) == CGL_RGB565(24, 8, 8),
              "the last stop is reached at the far edge (0x%04X)", (unsigned)PX(r.x0 + 5, r.y1));
        CHECK(PX(r.x0 + 5, r.y0) == CGL_RGB565(255, 255, 64),
              "the first stop is at the near edge (0x%04X)", (unsigned)PX(r.x0 + 5, r.y0));
    }

    img_dump_ppm("build/gradient_test.ppm", 0, s_fb, FB_W, FB_H);
    img_dump_bmp("build/gradient_test.bmp", 0, s_fb, FB_W, FB_H);
}

/* -------------------------------------------------------------------------- */
/* 9. ordered dither: the banding is gone, nothing else moved                  */
/* -------------------------------------------------------------------------- */

/**
 * The dither is the answer to a question a screenshot *cannot* answer either:
 * "is this ramp smooth, or is it 18 flat bands that happen to be 1 level
 * apart?" What is measured here is the three properties the file comment
 * promises, all of them numeric:
 *
 *   a. **A flat fill is untouched.** The threshold reaches at most 255/256 into
 *      the next level, so a value already on a level truncates back onto it.
 *      This is the property that makes dithering safe to leave on: it cannot
 *      speckle a solid colour.
 *   b. **The bands are gone.** "Gone" is a number, not an impression: the
 *      longest run of identical rows down a column. The demo sky (a dim
 *      3-stop vertical ramp) produced an **18-row** flat run before the
 *      dither; a 4x4 matrix cannot produce one longer than 4 -- and in practice
 *      not even that, because the four x phases of a row differ too.
 *   c. **It is unbiased.** A 4x4 tile of a dithered fill averages back to the
 *      colour `cgl_gradient_at()` names for that position, to within one level
 *      (one level is the quantisation itself: the exact value sits *between*
 *      two levels and the tile mean is one of them or the other).
 *
 * Compiled with `CGL_CFG_GRADIENT_DITHER = 0` this whole section degrades to a
 * statement about the plain truncation, which is the point: it must pass in
 * both configurations. (b) cannot -- and that is the honest failure, the 18-row
 * band is exactly what turning the dither off buys back.
 */
static void test_dither(void)
{
    /* The demo sky: a dim 3-stop vertical ramp, the case that showed the
       striping. 150 rows, 18 distinct colours, one of them 18 rows tall. */
    cgl_gradient_t sky;
    cgl_gradient_t flat;
    cgl_rect_t r = cgl_rect_wh(4, 4, 200, 153);
    int16_t x;
    int16_t y;
    int max_run = 0;
    int bad_tile = 0;

    cgl_gradient_init(&sky, CGL_GRAD_V);
    (void)cgl_gradient_add_stop(&sky, 0u, CGL_RGB565(16, 20, 40));
    (void)cgl_gradient_add_stop(&sky, 160u, CGL_RGB565(60, 30, 10));
    (void)cgl_gradient_add_stop(&sky, 256u, CGL_RGB565(120, 60, 10));

    /* (a) flat fill: every pixel the exact colour, bit for bit. */
    cgl_gradient_init(&flat, CGL_GRAD_V);
    (void)cgl_gradient_add_stop(&flat, 0u, CGL_RGB565(16, 20, 40));
    (void)cgl_gradient_add_stop(&flat, 256u, CGL_RGB565(16, 20, 40));
    scene_begin();
    canvas_begin();
    cgl_canvas_fill_rect_gradient_stops(&s_canvas, r, &flat);
    for (y = r.y0; y <= r.y1; y++)
    {
        for (x = r.x0; x <= r.x1; x++)
        {
            CHECK(PX(x, y) == CGL_RGB565(16, 20, 40),
                  "a flat fill must not be dithered (x=%d y=%d got 0x%04X)",
                  (int)x, (int)y, (unsigned)PX(x, y));
        }
    }

    /* (b) banding: longest run of identical rows down one column. */
    scene_begin();
    canvas_begin();
    cgl_canvas_fill_rect_gradient_stops(&s_canvas, r, &sky);
    for (x = r.x0; x <= r.x1; x += 8)
    {
        int run = 1;

        for (y = (int16_t)(r.y0 + 1); y <= r.y1; y++)
        {
            if (PX(x, y) == PX(x, (int16_t)(y - 1)))
            {
                run++;
                if (run > max_run)
                {
                    max_run = run;
                }
            }
            else
            {
                run = 1;
            }
        }
    }
#if CGL_CFG_GRADIENT_DITHER
    CHECK(max_run <= 4,
          "a 4x4 dither cannot produce a flat run longer than 4 rows (got %d)",
          max_run);
#else
    /* The honest statement about turning the dither off: the ramp comes back
       quantised, and this ramp is the one that showed it (18 rows, measured
       before the dither existed). */
    CHECK(max_run > 4,
          "with the dither off this ramp is expected to quantise into flat runs "
          "longer than 4 rows (got %d)", max_run);
#endif

    /* (c) unbiased: the tile mean is the exact colour, to one level. */
    for (y = r.y0; y + 3 <= r.y1; y += 4)
    {
        for (x = r.x0; x + 3 <= r.x1; x += 4)
        {
            cgl_color_t exact = cgl_gradient_at(&sky, cgl_math_frac_q8(y, r.y0, r.y1));
            int k;

            for (k = 0; k < 3; k++)
            {
                int sum = 0;
                int16_t i;
                int want = chan(exact, k);
                int mean;

                for (i = 0; i < 4; i++)
                {
                    int16_t j;

                    for (j = 0; j < 4; j++)
                    {
                        sum += chan(PX((int16_t)(x + j), (int16_t)(y + i)), k);
                    }
                }
                mean = (sum + 8) / 16;
                if (mean - want > 1 || want - mean > 1)
                {
                    bad_tile++;
                }
            }
        }
    }
    CHECK(bad_tile == 0, "%d 4x4 tiles average more than 1 level off the exact colour",
          bad_tile);

    /* (d) Bounded per pixel, and only upwards. The tile mean of (c) says the
       *neighbourhood* is right; this says no single pixel is allowed to be
       anywhere else. A pixel two levels up is a speckle (a bright dot on a dim
       backdrop, which is more visible than the band it replaced); a pixel one
       level *down* is what a bias subtracted instead of added would do, and what
       a missing clamp looks like once a channel saturates. Both are one
       comparison away here and invisible to (c), which averages them away. */
    {
        int out_of_bounds = 0;
        int worst = 0;

        for (y = r.y0; y <= r.y1; y++)
        {
            cgl_color_t exact = cgl_gradient_at(&sky, cgl_math_frac_q8(y, r.y0, r.y1));
            int k;

            for (k = 0; k < 3; k++)
            {
                int base = chan(exact, k);

                for (x = r.x0; x <= r.x1; x++)
                {
                    int d = chan(PX(x, y), k) - base;

                    if ((d < 0) || (d > 1))
                    {
                        out_of_bounds++;
                    }
                    if (d > worst)
                    {
                        worst = d;
                    }
                }
            }
        }
        CHECK(out_of_bounds == 0,
              "%d pixels left the {exact, exact+1} window of their own row "
              "(worst offset %d levels)", out_of_bounds, worst);
        CHECK(worst == 0 || worst == 1,
              "the bias may move a pixel by one level, not %d", worst);
    }

    /* The two images this section is about, so the effect can be looked at as
       well as measured (build/gradient_sky.bmp; compiled with
       CGL_CFG_GRADIENT_DITHER = 0 it is the plain truncation, i.e. the before). */
    img_dump_ppm("build/gradient_sky.ppm", 0, s_fb, FB_W, FB_H);
    img_dump_bmp("build/gradient_sky.bmp", 0, s_fb, FB_W, FB_H);
}

/* -------------------------------------------------------------------------- */
/* 10. the band pipeline must not be able to tell that it is a band pipeline   */
/* -------------------------------------------------------------------------- */

/**
 * The one property of this module that a picture cannot settle at all: the
 * dither threshold is a pure function of the **absolute screen pixel**, so it
 * does not matter which band a row happens to be drawn in.
 *
 * Why it needs an assertion of its own. A dither that was re-anchored to the band
 * -- a band-local row index, a counter that restarts per band, or the tempting
 * "improvement", error diffusion carrying a remainder from the previous row --
 * produces a picture that looks exactly as smooth as the correct one, and every
 * assertion above passes, because every one of them draws into a single
 * full-height canvas. It only breaks at the seam: the four rows of band k and
 * the four of band k+1 stop being one texture, and on the panel that is a 1 px
 * line across the screen, 43 times a frame.
 *
 * So the ramp is rendered **twice**. Once the way the rest of this file does it
 * (one canvas over the whole screen), and once the way `cgl_display_present()`
 * really does it: a canvas of CGL_CFG_BAND_H rows over the same buffer, knowing
 * the screen number of its first row, with its clip set to the band, and the
 * widget tree re-drawn from the top for every band. The two images have to be
 * **bit identical** -- a tolerance of one level would hide exactly the defect
 * being tested, which is one pixel wide.
 *
 * A height of one row is rendered as well. It is not a binding the presenter ever
 * uses, and that is the point: it is the extreme of the same property, and an
 * implementation that keys anything off the canvas -- "how tall am I", "which row
 * of my buffer is this" -- fails it at once.
 */
static void test_band_seam(void)
{
    cgl_gradient_t sky;
    cgl_rect_t r = cgl_rect(0, 0, (int16_t)(FB_W - 1), (int16_t)(FB_H - 1));
    int16_t heights[2];
    int h;
    int32_t i;

    cgl_gradient_init(&sky, CGL_GRAD_V);
    (void)cgl_gradient_add_stop(&sky, 0u, CGL_RGB565(16, 20, 40));
    (void)cgl_gradient_add_stop(&sky, 160u, CGL_RGB565(60, 30, 10));
    (void)cgl_gradient_add_stop(&sky, 256u, CGL_RGB565(120, 60, 10));

    /* The reference: one band, the whole screen. */
    scene_begin();
    canvas_begin();
    cgl_canvas_fill_rect_gradient_stops(&s_canvas, r, &sky);
    for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
    {
        s_ref[i] = s_fb[i];
    }

    heights[0] = (int16_t)CGL_CFG_BAND_H;
    heights[1] = 1;

    for (h = 0; h < 2; h++)
    {
        int16_t band_h = heights[h];
        int16_t top;
        int32_t first_bad = -1;

        scene_begin();
        for (top = 0; top < (int16_t)FB_H; top = (int16_t)(top + band_h))
        {
            cgl_canvas_t band_canvas;
            cgl_rect_t band = cgl_rect(0, top, (int16_t)(FB_W - 1),
                                       (int16_t)(top + band_h - 1));

            /* The display layer's binding, exactly: a buffer that starts at the
               band's first row, that row's screen number, and the band as clip.
               The rectangle handed to the fill is the *same* one every time --
               the widget does not know it is being drawn 43 times. */
            cgl_canvas_init(&band_canvas, s_fb + ((int32_t)top * (int32_t)FB_W),
                            (int16_t)FB_W, band_h, top);
            cgl_canvas_set_clip(&band_canvas, band);
            cgl_canvas_fill_rect_gradient_stops(&band_canvas, r, &sky);
        }

        for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
        {
            if (s_fb[i] != s_ref[i])
            {
                first_bad = i;
                break;
            }
        }
        CHECK(first_bad < 0,
              "band height %d: bands and one whole-screen canvas must be bit "
              "identical (first difference at x=%d y=%d: 0x%04X vs 0x%04X)",
              (int)band_h, (int)(first_bad % (int32_t)FB_W),
              (int)(first_bad / (int32_t)FB_W),
              (unsigned)s_fb[first_bad], (unsigned)s_ref[first_bad]);
    }
}

/* -------------------------------------------------------------------------- */
/* 11. a row's average must not depend on the row's phase                      */
/* -------------------------------------------------------------------------- */

/**
 * The one property of the dither **table** -- as opposed to the dither itself --
 * that is visible at all, and the one that stayed invisible for a whole round of
 * review because nothing here could see it.
 *
 * A vertical ramp holds one colour per row, so `grad__rect_v_dither()` samples
 * the ramp once per row and writes the row from four pre-packed colours, one per
 * x phase. The row's average brightness is therefore exactly
 * `sum(one row of the table) / 4`, and if the table's rows do not sum to the
 * same value then every row of the ramp is offset by its own amount -- a
 * period-4 sawtooth laid on the row average. On the
 * demo's dim sky that measured 0.29 of a level peak to peak and is exactly the
 * "there is still a little striping" that a picture review keeps coming back
 * with. It is invisible to every other check in this file: each of those rows is
 * locally correct, the 4x4 tile average is exact, and no pixel is ever more than
 * one level from its own row's answer.
 *
 * How it is measured, without a single float: the *row average* down the ramp
 * (64 pixels wide, i.e. sixteen whole periods, so the average is over the four
 * phases exactly), detrended with the **chord** (`v[i] - v[0] - i*(v[n-1]-v[0])/(n-1)`,
 * scaled by `n-1` to stay integral), then folded modulo 4 -- the table's height,
 * which is also the phase the renderer keys on (`sy & 3`, and this canvas has
 * origin 0, so the screen row is the buffer row). The chord removes any straight
 * ramp exactly, so what is left folded is only the phase-dependent part.
 *
 * Measured (1/256 of a level, worst channel):
 *
 *     table                worst |folded|
 *     the demo sky, this tree            6    (0.023 level)
 *     the demo sky, a Bayer table       73    (0.285 level)
 *     this table, dither off            39    (0.152 level)
 *
 * so the bound below is 24 -- three times the shipping number and a third of the
 * one this section exists to catch. Turning the dither off is the third line:
 * there the phase dependence *is* the quantisation (a flat run of rows is what
 * the undithered ramp is), which is the honest statement about that
 * configuration and is why it is the opposite assertion rather than a skip.
 * (`CGL_CFG_GRADIENT_DITHER = 0` must be built by hand to be tested; see the
 * file comment in cgl_gradient.c.)
 *
 * The horizontal direction is not measured here: a horizontal ramp reads one
 * table *column* per screen column, and the table is balanced on both axes (its
 * 2x2 blocks are, too, which is the stronger property -- see `cgl__dither4`), so
 * the same defect would need a transposed table. Sections 4 and 9 cover the
 * horizontal ramp's own behaviour.
 */
static void test_row_average_phase(void)
{
    /* The demo sky, the ramp the striping was reported on. 64 px wide and 172
       rows: a whole number of periods in both directions, so every phase gets
       the same number of samples and the fold is not weighted. */
    cgl_gradient_t sky;
    cgl_rect_t r = cgl_rect_wh(0, 0, 64, (int16_t)FB_H);
    int worst = 0;
    int ch;

    cgl_gradient_init(&sky, CGL_GRAD_V);
    (void)cgl_gradient_add_stop(&sky, 0u, CGL_RGB565(16, 20, 40));
    (void)cgl_gradient_add_stop(&sky, 160u, CGL_RGB565(60, 30, 10));
    (void)cgl_gradient_add_stop(&sky, 256u, CGL_RGB565(120, 60, 10));

    scene_begin();
    canvas_begin();
    cgl_canvas_fill_rect_gradient_stops(&s_canvas, r, &sky);

    /* The buffer really holds the ramp, so a green field cannot pass this. */
    CHECK(PX(0, 0) == CGL_RGB565(16, 20, 40),
          "the near end of the ramp must be the first stop (0x%04X)", (unsigned)PX(0, 0));
    CHECK(PX(0, (int16_t)(FB_H - 1)) == CGL_RGB565(120, 60, 10),
          "the far end must be the last stop (0x%04X)", (unsigned)PX(0, (int16_t)(FB_H - 1)));

    for (ch = 0; ch < 3; ch++)
    {
        int32_t acc[4] = { 0, 0, 0, 0 };
        int32_t cnt[4] = { 0, 0, 0, 0 };
        int32_t v0;
        int32_t vn;
        int32_t lo;
        int32_t hi;
        int y;
        int p;

        /* The row average, in 1/256 of a level: 64 pixels of a 0..31 / 0..63
           channel average to `sum / 64` levels, i.e. `sum * 4` in 1/256. */
        for (y = 0; y < (int)FB_H; y++)
        {
            int32_t sum = 0;
            int16_t x;

            for (x = 0; x < 64; x++)
            {
                sum += chan(PX(x, (int16_t)y), ch);
            }
            s_rowavg[y] = sum * 4;
        }

        v0 = s_rowavg[0];
        vn = s_rowavg[FB_H - 1];
        for (y = 0; y < (int)FB_H; y++)
        {
            int32_t res = (s_rowavg[y] * (int32_t)(FB_H - 1)) -
                          ((v0 * (int32_t)(FB_H - 1)) + ((int32_t)y * (vn - v0)));

            p = y & 3;
            acc[p] += res;
            cnt[p]++;
        }
        for (p = 0; p < 4; p++)
        {
            int32_t m = acc[p] / cnt[p];

            if (p == 0)
            {
                lo = m;
                hi = m;
            }
            else if (m < lo)
            {
                lo = m;
            }
            else if (m > hi)
            {
                hi = m;
            }
        }
        {
            int spread = (int)((hi - lo) / (int32_t)(FB_H - 1));

            if (spread > worst)
            {
                worst = spread;
            }
        }
    }

#if CGL_CFG_GRADIENT_DITHER
    CHECK(worst <= 24,
          "a row of the dither table must not be brighter than another: the row "
          "average of a vertical ramp wobbles by %d (1/256 of a level, = %.3f "
          "level) -- the table's rows are not balanced",
          worst, (double)worst / 256.0);
#else
    /* Dither off: the row average *is* the quantised ramp, so its phase
       dependence is the flat run, not a table defect. */
    CHECK(worst > 24,
          "with the dither off the row average is the quantised ramp and does "
          "depend on the row (got %d, 1/256 of a level)", worst);
#endif
}

/* -------------------------------------------------------------------------- */

int main(void)
{
    printf("gradient_test\n");

    test_lerp();
    test_descriptor();
    test_rect_vertical();
    test_rect_horizontal();
    test_two_paths_agree();
    test_pan_and_clip();
    test_disc();
    test_stops_and_gallery();
    test_dither();
    test_band_seam();
    test_row_average_phase();

    if (s_fails != 0)
    {
        printf("gradient_test: %d FAILURE(S)\n", s_fails);
        return 1;
    }
    printf("gradient_test: ok (wrote build/gradient_test.ppm / .bmp)\n");
    return 0;
}
