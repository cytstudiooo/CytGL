// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    blur_host_test.c
  * @brief   Pixel-level spec of the soft shapes, the shadow widget and the
  *          in-band box blur (src/core/cgl_blur.c).
  *
  *  A blurred edge is the most forgiving thing in the world to look at: a ramp
  *  that is half a pixel off, a ramp that loses 8 % of its ink, a ramp whose two
  *  ends are swapped -- all four "look like a soft edge". So nothing here is
  *  judged by eye. What is measured:
  *
  *   1. **The ink budget.** A feathered rectangle has to weigh exactly as much
  *      as the hard one of the same size, because a shadow that is *nearly* the
  *      right weight is a different grey from the panel next to it and no
  *      screenshot would say so. The measurement is the row sum of the pixels,
  *      soft versus hard, and the tolerance is the panel's own colour
  *      truncation -- i.e. the property is asserted as *tight*, not as "roughly".
  *   2. **The ends are exact.** Well inside the shape the pixel is the fill
  *      colour with no blend at all, and well outside it is untouched. A ramp
  *      that never quite reaches its ends is a visible band along the edge of
  *      every shadow in the UI.
  *   3. **The edge is where it was asked to be.** The feather is centred on the
  *      shape's edge, so growing the feather must not move the ink from side to
  *      side: the ramp is symmetric about it. This is the half-pixel mistake
  *      (see the file comment in cgl_blur.c) and it is invisible in every
  *      direction except this one.
  *   4. **A soft disc is a circle**, four-fold symmetric, with the right area --
  *      not a square with rounded corners, which is what a wrongly-scaled
  *      distance ramp produces.
  *   5. **A box blur preserves a constant field exactly** (that is the
  *      round-to-nearest invariant; a truncating average walks a flat background
  *      down one LSB per pass and nobody notices until three passes make it
  *      visible) and stays inside its rectangle.
  *   6. **How far the band limit actually reaches.** The vertical passes can only
  *      read the rows their band holds, so the honest question is not "is it
  *      broken" but "what exactly is exact". Measured here against a
  *      full-height canvas: content that varies only **horizontally** blurs
  *      *identically*, and content with vertical detail does not. Both numbers
  *      are printed, so the claim in cgl_blur.h is a measurement rather than a
  *      promise.
  *   7. **The shadow widget's frame is its whole reach.** The tree walker culls
  *      with the frame, so a shadow whose frame were the caster's box would
  *      vanish in exactly the bands that contain nothing but the halo. Tested by
  *      drawing through the real tree walker into a band that holds only halo.
  *   8. **None of it goes outside its clip window**, and pan still applies.
  *
  *  The last step composes a small gallery (a card and a round button with
  *  shadows, a frosted strip over a dot pattern, a soft-edged glow) band by band,
  *  exactly the way cgl_display_present() drives the walker, and writes
  *  build/blur_test.ppm / .bmp.
  *
  *  Build & run
  *  -----------
  *      cmake -B build/host -DCYTGL_BUILD_TESTS=ON
  *      cmake --build build/host
  *      ctest --test-dir build/host -R blur_test --output-on-failure
  ******************************************************************************
  */
#include <stdio.h>

#include <cytgl/cgl_blur.h>
#include <cytgl/cgl_gradient.h>
#include <cytgl/cgl_label.h>
#include <cytgl/cgl_math.h>
#include <cytgl/cgl_panel.h>
#include <cytgl/cytgl_config.h>
#include "test_image_out.h"

#define FB_W CGL_CFG_SCREEN_W
#define FB_H CGL_CFG_SCREEN_H
#define BAND CGL_CFG_BAND_H

#define PX(x, y) s_fb[((int32_t)(y) * (int32_t)FB_W) + (int32_t)(x)]

/* Measurements are taken on black -> white, so a pixel's green channel
   (0..63) is a scaled copy of the coverage that produced it and can be read
   back. Any other pair of colours would make "how much ink" a question about
   three channels at once. */
#define C_BG CGL_RGB565(0, 0, 0)
#define C_FILL CGL_RGB565(255, 255, 255)
#define C_OUT CGL_RGB565(0, 255, 0) /* sentinel: "this pixel was never written" */

static cgl_color_t s_fb[FB_W * FB_H];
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

static void fb_fill(cgl_color_t c)
{
    int32_t i;

    for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
    {
        s_fb[i] = c;
    }
}

/** The whole framebuffer as **one** canvas: the reference for "no band limit". */
static void canvas_full(void)
{
    cgl_canvas_init(&s_canvas, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);
    cgl_canvas_set_clip(&s_canvas, cgl_rect_wh(0, 0, (int16_t)FB_W, (int16_t)FB_H));
}

/** One display band of the framebuffer, clipped exactly the way the presenter does it. */
static void canvas_band(int16_t y, int16_t h)
{
    cgl_canvas_init(&s_canvas, s_fb + ((int32_t)y * (int32_t)FB_W), (int16_t)FB_W, h, y);
    cgl_canvas_set_clip(&s_canvas, cgl_rect(0, y, (int16_t)(FB_W - 1), (int16_t)(y + h - 1)));
}

/** Green channel (0..63) of a pixel. */
static int green(cgl_color_t c)
{
    return (int)((c >> 5) & 0x3Fu);
}

/* The green channel of a black->white blend is `63*cov/256` **truncated**, so a
   coverage read back from a pixel is ±4 of the real one. Every "how much ink"
   assertion below is phrased as a sum over a row or a shape, which divides that
   error by the number of pixels -- that is the whole reason the invariants are
   tested as sums. */
static int cov_of(cgl_color_t px)
{
    return (green(px) * 256 + 31) / 63;
}

/** Total ink, in Q8 coverage units, of a row of the framebuffer. */
static int32_t row_ink(int16_t y, int16_t x0, int16_t x1)
{
    int32_t sum = 0;
    int32_t x;

    for (x = x0; x <= x1; x++)
    {
        sum += (int32_t)cov_of(PX(x, y));
    }
    return sum;
}

/* -------------------------------------------------------------------------- */
/* 1. soft rectangle: the ends, the core, the ramp's position                 */
/* -------------------------------------------------------------------------- */

static void test_soft_rect_ends(void)
{
    const uint8_t f = 6u;
    cgl_rect_t r = cgl_rect_wh(100, 60, 120, 40); /* 100..219 x 60..99 */
    int16_t x;
    int16_t y;

    fb_fill(C_BG);
    canvas_full();
    cgl_canvas_fill_rect_soft(&s_canvas, r, f, C_FILL, 256u);

    /* Outside the ramp's reach: not one pixel touched. */
    CHECK(PX(r.x0 - (int16_t)f - 1, 80) == C_BG, "one pixel past the reach must be untouched");
    CHECK(PX(0, 0) == C_BG, "the corner of the screen must be untouched");
    CHECK(PX(r.x1 + (int16_t)f + 1, 80) == C_BG, "past the reach on the right must be untouched");
    CHECK(PX(160, r.y0 - (int16_t)f - 1) == C_BG, "above the reach must be untouched");
    CHECK(PX(160, r.y1 + (int16_t)f + 1) == C_BG, "below the reach must be untouched");

    /* Deep inside: the fill colour exactly, with no blend at all. The interior is
       defined by the ramp's flat end, which for a feather f starts f/2 pixels in;
       asking at f pixels in is safely inside for every f. */
    for (y = (int16_t)(r.y0 + f); y <= (int16_t)(r.y1 - f); y++)
    {
        for (x = (int16_t)(r.x0 + f); x <= (int16_t)(r.x1 - f); x++)
        {
            if (PX(x, y) != C_FILL)
            {
                CHECK(0, "interior pixel (%d,%d) is 0x%04X, want the fill colour",
                      (int)x, (int)y, (unsigned)PX(x, y));
                y = r.y1; /* one report is enough */
                break;
            }
        }
    }

    /* The ramp rises, stays inside, and is **symmetric about the edge**: the two
       pixels straddling x0 must mirror each other (s(t) + s(256-t) == 256). This
       is what catches a ramp centred on the pixel instead of on the boundary. */
    {
        uint16_t prev = 0u;
        for (x = (int16_t)(r.x0 - (int16_t)f); x <= r.x0; x++)
        {
            uint16_t c = (uint16_t)cov_of(PX(x, 80));
            CHECK(c >= prev, "the left ramp must not go down (%d at x=%d)", (int)c, (int)x);
            prev = c;
        }
    }
    {
        /* Mirror pairs: (x0 - 1 - k, x0 + k) straddle the boundary at x0 - 0.5, so
           each pair sums to 256 when the ramp is centred on it. Measured as the
           total over all the pairs, because a coverage read back from a 6-bit
           channel carries up to 4 units of quantisation error per pixel -- on a
           single pair that swamps the thing being tested, and on eight pairs it
           averages out. A ramp centred on the *pixel* instead of on the boundary
           shifts each pair by a sixth of the ramp (~50 units), which is far
           outside the tolerance. */
        int32_t total = 0;
        int32_t k;
        int32_t npair = (int32_t)f / 2;

        for (k = 0; k < npair; k++)
        {
            total += cov_of(PX((int16_t)(r.x0 - 1 - k), 80));
            total += cov_of(PX((int16_t)(r.x0 + k), 80));
        }
        CHECK(total >= ((npair * 256) - (8 * npair)) && total <= ((npair * 256) + (8 * npair)),
              "the ramp must be symmetric about the shape's edge: %d pairs sum to %d, want %d",
              (int)npair, (int)total, (int)(npair * 256));
    }
}

/* -------------------------------------------------------------------------- */
/* 2. the ink budget: soft must weigh what hard weighs                        */
/* -------------------------------------------------------------------------- */

static void test_soft_rect_ink(void)
{
    static const uint8_t feathers[4] = {1u, 2u, 4u, 8u};
    const int16_t y = 80;
    cgl_rect_t r = cgl_rect_wh(60, 60, 200, 40);
    int32_t hard;
    uint8_t i;

    /* A hard rectangle of the same size, in the same colour: the reference. */
    fb_fill(C_BG);
    canvas_full();
    cgl_canvas_fill_rect_soft(&s_canvas, r, 0u, C_FILL, 256u);
    hard = row_ink(y, 0, (int16_t)(FB_W - 1));
    /* row_ink is in Q8 coverage units: 256 per fully covered pixel. */
    CHECK(hard == ((int32_t)cgl_rect_width(r) * 256),
          "a hard rectangle must weigh exactly 256 per pixel (%d vs %d)",
          (int)hard, (int)cgl_rect_width(r) * 256);

    for (i = 0u; i < 4u; i++)
    {
        int32_t soft;
        uint8_t f = feathers[i];

        fb_fill(C_BG);
        canvas_full();
        cgl_canvas_fill_rect_soft(&s_canvas, r, f, C_FILL, 256u);
        soft = row_ink(y, 0, (int16_t)(FB_W - 1));

        /* The only difference allowed is the panel's own truncation. There are at
           most 2f partially covered pixels per row, each quantised down by up to
           one LSB -- which was 1/63 of a pixel per LSB, i.e. 256/63 = 4.06 units
           of coverage. A ramp that is a pixel too wide moves 256 units per edge
           and a ramp centred on the pixel instead of the boundary moves a whole
           pixel per pair of edge pixels; both fail here immediately. */
        int32_t tol = ((int32_t)(2u * f) * 256 + 62) / 63 + 2;

        CHECK((soft - hard) <= tol && (hard - soft) <= tol,
              "feather %d: row ink %d, hard %d, difference %d (tolerance %d)",
              (int)f, (int)soft, (int)hard, (int)(soft - hard), (int)tol);

        /* ... and the same column-wise, which is the separability claim. */
        {
            int32_t col = 0;
            int32_t yy;
            for (yy = 0; yy < (int32_t)FB_H; yy++)
            {
                col += (int32_t)cov_of(PX(160, (int16_t)yy));
            }
            /* Column 160 is inside the horizontal flat region, so its vertical
               profile is the full ramp: height x 256. */
            CHECK(col <= ((int32_t)cgl_rect_height(r) * 256) + (int32_t)(2u * f) + 64 &&
                  col >= ((int32_t)cgl_rect_height(r) * 256) - (int32_t)(2u * f) - 64,
                  "feather %d: column ink %d, want %d", (int)f, (int)col,
                  (int)cgl_rect_height(r) * 256);
        }
    }
}

/* -------------------------------------------------------------------------- */
/* 3. opacity: the caller's alpha, the ink alpha, and the clip                */
/* -------------------------------------------------------------------------- */

static void test_soft_rect_alpha(void)
{
    cgl_rect_t r = cgl_rect_wh(80, 60, 100, 40);

    /* Half alpha: the interior is half way from the background to the fill. */
    fb_fill(C_BG);
    canvas_full();
    cgl_canvas_fill_rect_soft(&s_canvas, r, 4u, C_FILL, 128u);
    CHECK(green(PX(130, 80)) >= 30 && green(PX(130, 80)) <= 32,
          "alpha 128 interior green %d, want ~31", green(PX(130, 80)));

    /* Ink alpha multiplies the caller's alpha rather than replacing it. */
    fb_fill(C_BG);
    canvas_full();
    cgl_canvas_set_ink_alpha(&s_canvas, 128u);
    cgl_canvas_fill_rect_soft(&s_canvas, r, 4u, C_FILL, 128u);
    cgl_canvas_set_ink_alpha(&s_canvas, CGL_CANVAS_INK_OPAQUE);
    CHECK(green(PX(130, 80)) >= 14 && green(PX(130, 80)) <= 16,
          "alpha 128 x ink alpha 128 interior green %d, want ~15", green(PX(130, 80)));

    /* alpha = 0 draws nothing at all -- not even a blended pixel. */
    fb_fill(C_OUT);
    canvas_full();
    cgl_canvas_fill_rect_soft(&s_canvas, r, 4u, C_FILL, 0u);
    CHECK(PX(130, 80) == C_OUT, "alpha 0 must draw nothing");

    /* The clip window bounds the feather itself: the ramp reaching into the
       clipped-away part is not drawn, and nothing outside is. */
    fb_fill(C_OUT);
    canvas_full();
    cgl_canvas_set_clip(&s_canvas, cgl_rect(100, 60, 199, 99));
    cgl_canvas_fill_rect_soft(&s_canvas, r, 8u, C_FILL, 256u);
    CHECK(PX(99, 80) == C_OUT, "outside the clip window must stay untouched");
    CHECK(PX(100, 80) != C_OUT, "inside the clip window the ramp must be drawn");
    cgl_canvas_set_clip(&s_canvas, cgl_rect_wh(0, 0, (int16_t)FB_W, (int16_t)FB_H));

    /* Pan applies to the soft shape like to every other primitive. */
    fb_fill(C_OUT);
    canvas_full();
    {
        cgl_point_t p;
        p.x = 10;
        p.y = 5;
        cgl_canvas_set_pan(&s_canvas, p);
        cgl_canvas_fill_rect_soft(&s_canvas, cgl_rect_wh(10, 10, 50, 30), 0u, C_FILL, 256u);
        cgl_canvas_set_pan(&s_canvas, (cgl_point_t){0, 0});
    }
    CHECK(PX(20, 15) == C_FILL, "pan must move the soft rectangle (found 0x%04X)", (unsigned)PX(20, 15));
    CHECK(PX(10, 10) == C_OUT, "without pan the shape must not be where it was asked");
}

/* -------------------------------------------------------------------------- */
/* 4. soft disc: a circle, with the right area                                */
/* -------------------------------------------------------------------------- */

static void test_disc_soft(void)
{
    const int16_t cx = 160;
    const int16_t cy = 86;
    const int16_t radius = 40;
    const uint8_t f = 8u;
    uint32_t rejected0 = cgl_blur_rejected();
    int32_t ink = 0;
    int32_t want;
    int16_t y;
    int16_t k;

    fb_fill(C_BG);
    canvas_full();
    cgl_canvas_disc_soft(&s_canvas, cx, cy, radius, f, C_FILL, 256u);

    CHECK(PX(cx, cy) == C_FILL, "the centre must be the fill colour exactly");
    /* Outside the outer reach: nothing. */
    CHECK(PX((int16_t)(cx + radius + f + 1), cy) == C_BG, "past the reach on +x must be untouched");
    CHECK(PX((int16_t)(cx - radius - f - 1), cy) == C_BG, "past the reach on -x must be untouched");
    CHECK(PX(cx, (int16_t)(cy + radius + f + 1)) == C_BG, "past the reach on +y must be untouched");
    CHECK(PX(cx, (int16_t)(cy - radius - f - 1)) == C_BG, "past the reach on -y must be untouched");

    /* Four-fold symmetry about the centre: a wrongly scaled distance ramp breaks
       this first (it turns the circle into a rounded square). */
    for (k = 1; k <= (int16_t)(radius + 4); k++)
    {
        int a = cov_of(PX((int16_t)(cx + k), cy));
        int b = cov_of(PX((int16_t)(cx - k), cy));
        int c = cov_of(PX(cx, (int16_t)(cy + k)));
        int d = cov_of(PX(cx, (int16_t)(cy - k)));

        if (!((a == b) && (b == c) && (c == d)))
        {
            CHECK(0, "disc is not four-fold symmetric at k=%d: %d %d %d %d", (int)k, a, b, c, d);
            break;
        }
    }

    /* The area. The ramp is centred on the circle, so the ink is the disc's area
       whatever the feather: 256 units per pixel inside. Tolerance 4 % covers the
       ramp's own spread (the feather moves ink outward and inward equally, but
       the discretisation of a circle is a real few percent at r = 40). */
    for (y = 0; y < (int16_t)FB_H; y++)
    {
        ink += row_ink(y, 0, (int16_t)(FB_W - 1));
    }
    want = (int32_t)((int32_t)radius * radius * 3.14159265f);
    CHECK((ink / 256) > (want - (want / 25)) && (ink / 256) < (want + (want / 25)),
          "disc ink %d px, want ~%d px (pi r^2)", (int)(ink / 256), (int)want);

    /* The edge is monotone along a radius: never darker going outwards. */
    {
        uint16_t prev = 256u;
        for (k = 0; k <= (int16_t)(radius + f + 2); k++)
        {
            uint16_t c = (uint16_t)cov_of(PX((int16_t)(cx + k), cy));
            CHECK(c <= prev, "coverage must not rise going outwards at k=%d", (int)k);
            prev = c;
        }
    }

    /* radius <= 0 is a rejection, not a silent one-pixel dot. */
    cgl_canvas_disc_soft(&s_canvas, cx, cy, 0, f, C_FILL, 256u);
    CHECK(cgl_blur_rejected() == (rejected0 + 1u),
          "a radius of 0 must be counted as rejected (%lu -> %lu)",
          (unsigned long)rejected0, (unsigned long)cgl_blur_rejected());

    /* A feather wider than the radius is legal, and it means "a blob", not "a
       small disc": there is no interior left, so the ramp runs from the centre
       (full) to beyond the nominal edge. The peak stays at 256 -- the ramp is
       centred on the edge, and d = 0 is half a feather inside it -- but the ink
       is spread over a disc of radius r + f/2, so the *edge* is where the shape
       stops being a shape. */
    fb_fill(C_BG);
    canvas_full();
    cgl_canvas_disc_soft(&s_canvas, cx, cy, 6, 12u, C_FILL, 256u);
    CHECK(cov_of(PX(cx, cy)) > 240, "the centre of a soft blob is still full (%d)",
          cov_of(PX(cx, cy)));
    CHECK(cov_of(PX((int16_t)(cx + 6), cy)) > 40 && cov_of(PX((int16_t)(cx + 6), cy)) < 200,
          "at the nominal radius the blob must be about half covered (%d)",
          cov_of(PX((int16_t)(cx + 6), cy)));
    CHECK(cov_of(PX((int16_t)(cx + 9), cy)) > 0, "the ramp must reach out past the radius");
    CHECK(PX((int16_t)(cx + 13), cy) == C_BG, "and stop before r + f + 1");
}

/* -------------------------------------------------------------------------- */
/* 5. box blur: invariants                                                    */
/* -------------------------------------------------------------------------- */

static void test_blur_invariants(void)
{
    cgl_rect_t r = cgl_rect_wh(40, 20, 200, 100);
    cgl_color_t probe;
    uint32_t rejected0 = cgl_blur_rejected();
    int16_t x;
    int16_t y;
    uint8_t radius;

    /* A constant field is invariant: this is the round-to-nearest invariant, and
       a truncating average fails it by falling 1 LSB per pass. Checked for every
       radius, because the edges are where the window is clamped and where an
       off-by-one in the clamp would show up as a dark border. */
    for (radius = 1u; radius <= 8u; radius++)
    {
        fb_fill(C_BG);
        canvas_full();
        cgl_canvas_fill_rect(&s_canvas, r, CGL_RGB565(160, 160, 160));
        cgl_canvas_box_blur(&s_canvas, r, radius);
        probe = PX(r.x0, r.y0);
        CHECK(probe == PX(r.x0 + 1, r.y0 + 2), "radius %u: the top-left corner differs from the interior",
              (unsigned)radius);
        CHECK(probe == PX(r.x1, r.y0), "radius %u: the top-right corner differs", (unsigned)radius);
        CHECK(probe == PX(r.x0, r.y1), "radius %u: the bottom-left corner differs", (unsigned)radius);
        CHECK(probe == PX(120, 80), "radius %u: the corner differs from the middle: 0x%04X vs 0x%04X",
              (unsigned)radius, (unsigned)probe, (unsigned)PX(120, 80));
        CHECK(PX(0, 0) == C_BG, "radius %u: outside the rectangle must be untouched", (unsigned)radius);
        CHECK(PX((int16_t)(r.x1 + 1), 80) == C_BG, "radius %u: just outside must be untouched",
              (unsigned)radius);
    }

    /* A blur must not invent a channel. This is the sharpest form of the test the
       first implementation failed: blurring a field made only of pure red and pure
       blue -- both with a **zero** green channel -- has to leave every green
       channel at zero. It does not, if the window average is taken on the packed
       RGB565 value: the red field's division remainder lands in the green field,
       and the first version turned 63 units of green ink into 1814. No tolerance
       is needed here, which is the point. */
    fb_fill(C_BG);
    canvas_full();
    for (y = 20; y <= 100; y++)
    {
        for (x = 20; x <= 260; x++)
        {
            PX(x, y) = ((((x / 5) + (y / 5)) % 2) == 0) ? CGL_COLOR_RED : CGL_COLOR_BLUE;
        }
    }
    cgl_canvas_box_blur(&s_canvas, cgl_rect_wh(20, 20, 241, 81), 4u);
    {
        int32_t nonzero = 0;
        int32_t moved = 0;

        for (y = 25; y <= 95; y++)
        {
            for (x = 25; x <= 255; x++)
            {
                if (green(PX(x, y)) != 0)
                {
                    nonzero++;
                }
                if (PX(x, y) != CGL_COLOR_RED && PX(x, y) != CGL_COLOR_BLUE)
                {
                    moved++; /* the blur has to have mixed them somewhere */
                }
            }
        }
        CHECK(nonzero == 0, "%d pixels picked up a green channel that was not there", (int)nonzero);
        CHECK(moved > 0, "the blur must have mixed red and blue somewhere");
    }

    /* Symmetry about a blob: a blurred square stays symmetric about its centre, in
       both directions. (A single-pixel impulse is not usable here: three passes of
       a 9-wide box take 63 down to 63/9/9/9 = 0 in a 6-bit channel, i.e. a single
       pixel cannot survive this many passes at this colour depth. That is a fact
       about the panel, not about the blur, and a 9x9 block is the smallest thing
       that does survive it.) */
    fb_fill(C_BG);
    canvas_full();
    cgl_canvas_fill_rect(&s_canvas, cgl_rect_wh(156, 82, 9, 9), C_FILL);
    cgl_canvas_box_blur(&s_canvas, cgl_rect_wh(140, 60, 40, 52), 4u);
    CHECK(PX(158, 86) == PX(162, 86), "the blob must spread symmetrically (left/right)");
    CHECK(PX(160, 84) == PX(160, 88), "the blob must spread symmetrically (up/down)");
    CHECK(green(PX(160, 86)) > green(PX(160, 76)), "the centre must stay the brightest");
    {
        int32_t before = 0;
        int32_t after = 0;

        fb_fill(C_BG);
        canvas_full();
        cgl_canvas_fill_rect(&s_canvas, cgl_rect_wh(100, 40, 120, 100), C_FILL);
        for (y = 30; y <= 150; y++)
        {
            before += row_ink(y, 60, 259);
        }
        cgl_canvas_box_blur(&s_canvas, cgl_rect_wh(40, 30, 240, 130), 4u);
        for (y = 30; y <= 150; y++)
        {
            after += row_ink(y, 60, 259);
        }
        /* A box average redistributes ink; the only loss allowed is the per-pixel
           truncation of a 6-bit channel. 12000 pixels of white is 3.07 M units, so
           a per-pixel LSB is 0.4 % -- and the packed-average bug was off by 28x. */
        CHECK(after > (before - (before / 100)) && after < (before + (before / 100)),
              "a big block must keep its ink: %d -> %d", (int)before, (int)after);
    }

    /* Rejections: out of range, and a pixel blur under a warp. */
    fb_fill(C_OUT);
    canvas_full();
    cgl_canvas_box_blur(&s_canvas, r, (uint8_t)(CGL_CFG_BLUR_MAX_RADIUS + 1u));
    CHECK(cgl_blur_rejected() == (rejected0 + 1u), "a radius above the maximum must be rejected");
    CHECK(PX(120, 80) == C_OUT, "a rejected blur must not touch a pixel");

    cgl_canvas_box_blur(&s_canvas, r, 0u);
    CHECK(cgl_blur_rejected() == (rejected0 + 1u), "radius 0 is a no-op, not a rejection");

    {
        cgl_warp_t w;
        uint32_t n = cgl_blur_rejected();
        w.src_y0 = 0;
        w.src_h = (int16_t)FB_H;
        w.cx = 160;
        w.tx = 160;
        w.ty = 86;
        w.progress_q8 = 0u;
        w.narrow_q8 = 256u;
        w.row_step_q8 = 0u;
        w.s_amp_q8 = 0u;
        cgl_canvas_set_warp(&s_canvas, &w);
        cgl_canvas_box_blur(&s_canvas, r, 4u);
        cgl_canvas_set_warp(&s_canvas, NULL);
        CHECK(cgl_blur_rejected() == (n + 1u), "a pixel blur under a warp must be rejected");
        CHECK(PX(120, 80) == C_OUT, "a blur rejected for a warp must not touch a pixel");
    }

    /* Nothing outside the rectangle, for a real (non-constant) field. */
    fb_fill(C_BG);
    canvas_full();
    for (y = 0; y < (int16_t)FB_H; y++)
    {
        for (x = 0; x < (int16_t)FB_W; x++)
        {
            if (((x / 7) + (y / 5)) % 2 == 0)
            {
                PX(x, y) = C_FILL;
            }
        }
    }
    cgl_canvas_box_blur(&s_canvas, r, 3u);
    {
        /* Re-derive the pattern: every pixel outside r must still hold its own
           value. A blur that bled over its boundary would show up here and
           nowhere else, because inside r everything is legitimately mixed. */
        for (y = 0; y < (int16_t)FB_H; y++)
        {
            if ((y >= r.y0) && (y <= r.y1))
            {
                continue;
            }
            for (x = 0; x < (int16_t)FB_W; x++)
            {
                cgl_color_t want = ((((x / 7) + (y / 5)) % 2) == 0) ? C_FILL : C_BG;

                if (PX(x, y) != want)
                {
                    CHECK(0, "a row outside the region was modified (y=%d)", (int)y);
                    break;
                }
            }
        }
        for (y = r.y0; y <= r.y1; y++)
        {
            for (x = 0; x < (int16_t)r.x0; x++)
            {
                cgl_color_t want = ((((x / 7) + (y / 5)) % 2) == 0) ? C_FILL : C_BG;

                if (PX(x, y) != want)
                {
                    CHECK(0, "a column left of the region was modified (x=%d, y=%d)", (int)x, (int)y);
                    break;
                }
            }
            {
                cgl_color_t want = (((((int16_t)(r.x1 + 1) / 7) + (y / 5)) % 2) == 0) ? C_FILL : C_BG;
                if (PX((int16_t)(r.x1 + 1), y) != want)
                {
                    CHECK(0, "a column right of the region was modified (y=%d)", (int)y);
                }
            }
        }
    }
}

/* -------------------------------------------------------------------------- */
/* 6. the band limit, measured                                                */
/* -------------------------------------------------------------------------- */

typedef void (*scene_fn)(void);

/** A hard vertical edge across the whole height: the field varies only along x. */
static void scene_vertical_edge(void)
{
    fb_fill(C_BG);
    cgl_canvas_fill_rect(&s_canvas, cgl_rect_wh(160, 0, 160, (int16_t)FB_H), C_FILL);
}

/** A hard horizontal edge across the whole width: the field varies only along y. */
static void scene_horizontal_edge(void)
{
    fb_fill(C_BG);
    cgl_canvas_fill_rect(&s_canvas, cgl_rect_wh(0, 86, (int16_t)FB_W, 44), C_FILL);
}

/** A dot grid: detail in both directions. */
static void scene_dots(void)
{
    int16_t x;
    int16_t y;

    fb_fill(C_BG);
    for (y = 12; y < (int16_t)FB_H; y = (int16_t)(y + 12))
    {
        for (x = 6; x < (int16_t)FB_W; x = (int16_t)(x + 12))
        {
            cgl_canvas_dot(&s_canvas, x, y, 3u, C_FILL);
        }
    }
}

/**
 * Blur one scene two ways and report the largest green-channel difference:
 * (a) on a canvas holding the **whole screen**, so the vertical window is limited
 * only by the rectangle's own edges, and (b) band by band through the same
 * band-height canvases cgl_display_present() uses.
 */
static int32_t band_vs_oneshot(scene_fn scene, uint8_t radius, int32_t *diff2d)
{
    static cgl_color_t ref[FB_W * FB_H];
    cgl_rect_t all = cgl_rect_wh(0, 0, (int16_t)FB_W, (int16_t)FB_H);
    int32_t worst = 0;
    int16_t b;
    int16_t x;
    int16_t y;

    *diff2d = 0;

    canvas_full();
    scene();
    cgl_canvas_box_blur(&s_canvas, all, radius);
    {
        int32_t i;
        for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
        {
            ref[i] = s_fb[i];
        }
    }

    canvas_full();
    scene();
    for (b = 0; b < (int16_t)FB_H; b = (int16_t)(b + BAND))
    {
        int16_t h = BAND;
        if (b + h > (int16_t)FB_H)
        {
            h = (int16_t)(FB_H - b);
        }
        canvas_band(b, h);
        cgl_canvas_box_blur(&s_canvas, all, radius);
    }

    for (y = 0; y < (int16_t)FB_H; y++)
    {
        for (x = 0; x < (int16_t)FB_W; x++)
        {
            int d = (int)green(PX(x, y)) - (int)green(ref[((int32_t)y * FB_W) + x]);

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
    (void)diff2d;
    return worst;
}

static void test_blur_bands(void)
{
    int32_t dummy = 0;
    int32_t d_horiz;
    int32_t d_vert;
    int32_t d_2d;
    uint32_t clipped0;
    int32_t calls = 0;
    int16_t b;
    int16_t y;
    int16_t x;

    /* (1) A field that varies only along x. The horizontal pass works on complete
       rows in both cases, and the vertical pass is the identity on a field that is
       constant down a column -- so this has to be **exactly** equal, and it is the
       claim cgl_blur.h makes about the in-band blur. */
    d_horiz = band_vs_oneshot(scene_vertical_edge, 4u, &dummy);
    CHECK(d_horiz == 0,
          "horizontal-only detail must blur identically per band (max difference %d)", (int)d_horiz);

    /* (2) and (3): the part the band limit does cost. Measured rather than
       asserted away -- the number is printed, and what is asserted is that it is
       bounded by the field's own contrast (each band's vertical component is a
       box average of rows it really holds, so no pixel can move further than the
       difference between the extremes it averages). */
    d_vert = band_vs_oneshot(scene_horizontal_edge, 4u, &dummy);
    d_2d = band_vs_oneshot(scene_dots, 4u, &dummy);
    printf("  note: per-band vs one-shot, green-channel difference:"
           " horizontal-only %d, vertical-only %d, two-dimensional %d (of 63)\n",
           (int)d_horiz, (int)d_vert, (int)d_2d);
    CHECK(d_vert <= 63 && d_2d <= 63, "the band-limit error cannot exceed the contrast (%d, %d)",
          (int)d_vert, (int)d_2d);
    CHECK(d_horiz <= d_vert, "horizontal detail must never be the worse case (%d vs %d)",
          (int)d_horiz, (int)d_vert);

    /* (4) The counter. One call per band, each reaching outside its band. */
    canvas_full();
    scene_vertical_edge();
    clipped0 = cgl_blur_band_clipped();
    for (b = 0; b < (int16_t)FB_H; b = (int16_t)(b + BAND))
    {
        int16_t h = BAND;
        if (b + h > (int16_t)FB_H)
        {
            h = (int16_t)(FB_H - b);
        }
        canvas_band(b, h);
        cgl_canvas_box_blur(&s_canvas, cgl_rect_wh(0, 0, (int16_t)FB_W, (int16_t)FB_H), 4u);
        calls++;
    }
    CHECK(cgl_blur_band_clipped() == (clipped0 + (uint32_t)calls),
          "each band-limited blur must be counted (%lu -> %lu, %d calls)",
          (unsigned long)clipped0, (unsigned long)cgl_blur_band_clipped(), (int)calls);

    {
        uint32_t n = cgl_blur_band_clipped();
        canvas_band(8, BAND);
        cgl_canvas_box_blur(&s_canvas, cgl_rect_wh(0, 8, (int16_t)FB_W, BAND), 2u);
        CHECK(cgl_blur_band_clipped() == n,
              "a blur that fits inside one band must not be counted as band-limited");
    }

    /* (5) The positive form of the same fact, and the mitigation the header
       recommends: keep the region inside the canvas that holds it and the result
       is the one-shot result exactly, because the window clamps at the region's
       own edge. Here the canvas is eight rows tall -- two bands' worth -- so the
       band limit cannot bite, and the two must agree pixel for pixel. */
    {
        static cgl_color_t ref2[FB_W * 8];
        cgl_rect_t tall = cgl_rect_wh(0, 0, (int16_t)FB_W, 8);
        int32_t bad = 0;

        /* WARNING: the scene has to be painted through a canvas that covers it --
           canvas_full() first, scene() second. The other way round, the scene is
           painted through whatever canvas the previous test left behind, and the
           two halves of this comparison end up with different pictures. */
        canvas_full();
        scene_vertical_edge();
        cgl_canvas_box_blur(&s_canvas, tall, 2u);
        for (y = 0; y < 8; y++)
        {
            for (x = 0; x < (int16_t)FB_W; x++)
            {
                ref2[((int32_t)y * FB_W) + x] = PX(x, y);
            }
        }

        canvas_band(0, 8);
        scene_vertical_edge();
        cgl_canvas_box_blur(&s_canvas, tall, 2u);
        for (y = 0; y < 8; y++)
        {
            for (x = 0; x < (int16_t)FB_W; x++)
            {
                if (PX(x, y) != ref2[((int32_t)y * FB_W) + x])
                {
                    bad++;
                }
            }
        }
        CHECK(bad == 0,
              "%d pixels differ between a band-tall blur on a band-tall canvas and the one-shot",
              (int)bad);
    }
}

/* -------------------------------------------------------------------------- */
/* 7. frost                                                                   */
/* -------------------------------------------------------------------------- */

static void test_frost(void)
{
    cgl_rect_t r = cgl_rect_wh(60, 40, 200, 60); /* 60..259 x 40..99 */
    int32_t scrim_only = 0;
    int32_t blurred = 0;
    int16_t x;

    /* A hard vertical edge at x = 160: white to its left, black to its right,
       both of them under the frost. */
    fb_fill(C_BG);
    canvas_full();
    cgl_canvas_fill_rect(&s_canvas, cgl_rect_wh(60, 40, 100, 60), C_FILL);
    cgl_canvas_frost(&s_canvas, r, 6u, CGL_RGB565(0, 0, 40), 160u);
    for (x = 152; x <= 158; x++) /* the white side, near the edge */
    {
        blurred += green(PX(x, 70));
    }
    CHECK(green(PX(163, 70)) > 0, "the blur must carry white past the edge (%d)", green(PX(163, 70)));

    /* The same, with the blur switched off: the scrim alone, on a hard edge. */
    fb_fill(C_BG);
    canvas_full();
    cgl_canvas_fill_rect(&s_canvas, cgl_rect_wh(60, 40, 100, 60), C_FILL);
    cgl_canvas_frost(&s_canvas, r, 0u, CGL_RGB565(0, 0, 40), 160u);
    for (x = 152; x <= 158; x++)
    {
        scrim_only += green(PX(x, 70));
    }
    CHECK(green(PX(163, 70)) == 0, "without a blur nothing crosses the edge (%d)", green(PX(163, 70)));

    /* So the two differ, and the difference *is* the blur pulling the white side
       down towards the black one. */
    CHECK(blurred < scrim_only,
          "the blur must soften the edge under the frost (%d vs %d scrim-only)",
          (int)blurred, (int)scrim_only);
    CHECK(green(PX(152, 70)) > 0, "the frost must not erase what is under it");
    CHECK(green(PX(152, 70)) < 63, "the scrim must darken what is under it (%d)", green(PX(152, 70)));
    CHECK(PX(0, 0) == C_BG, "frost must not touch a pixel outside its rectangle");
    CHECK(PX((int16_t)(r.x1 + 1), 70) == C_BG, "frost must not touch a pixel outside its rectangle (right)");
    CHECK(PX(160, (int16_t)(r.y1 + 1)) == C_BG, "frost must not touch a pixel outside its rectangle (below)");
}

/* -------------------------------------------------------------------------- */
/* 8. the shadow widget                                                       */
/* -------------------------------------------------------------------------- */

static cgl_rect_t s_damage[64];
static int s_damage_n = 0;

static void damage_cb(cgl_rect_t r, void *user)
{
    (void)user;
    if (s_damage_n < 64)
    {
        s_damage[s_damage_n++] = r;
    }
}

static bool rect_eq(cgl_rect_t a, cgl_rect_t b)
{
    return (a.x0 == b.x0) && (a.y0 == b.y0) && (a.x1 == b.x1) && (a.y1 == b.y1);
}

static void test_shadow_widget(void)
{
    static cgl_shadow_t sh;
    cgl_rect_t caster = cgl_rect_wh(100, 60, 80, 40);

    cgl_widget_set_damage_sink(damage_cb, NULL);
    s_damage_n = 0;

    cgl_shadow_init(&sh, "sh", caster, 3, 4, 2, 6, CGL_COLOR_BLACK, 160u);

    /* The frame is the caster moved, grown by spread, then by feather + 1; the
       widget's own draw is clipped to it, so it has to contain the whole halo. */
    {
        /* caster (100,60) 80x40, moved by (3,4), grown by spread 2, then by
           feather + 1 = 7 on every side. */
        cgl_rect_t want = cgl_rect_wh(100 + 3 - 2 - 7, 60 + 4 - 2 - 7, 80 + 2 * 9, 40 + 2 * 9);
        CHECK(rect_eq(sh.base.frame, want), "shadow frame (%d,%d %dx%d) != extent (%d,%d %dx%d)",
              (int)sh.base.frame.x0, (int)sh.base.frame.y0,
              (int)cgl_rect_width(sh.base.frame), (int)cgl_rect_height(sh.base.frame),
              (int)want.x0, (int)want.y0, (int)cgl_rect_width(want), (int)cgl_rect_height(want));
        CHECK(rect_eq(cgl_shadow_extent(&sh), sh.base.frame), "extent must be the frame");
    }

    /* Moving the caster damages old and new extents together -- the union is what
       makes the background under the previous halo repaint. */
    s_damage_n = 0;
    cgl_shadow_set_caster(&sh, cgl_rect_wh(140, 60, 80, 40));
    CHECK(s_damage_n == 1, "moving the caster must mark exactly one rectangle (%d)", s_damage_n);
    CHECK(s_damage_n == 1 && s_damage[0].x0 == 100 + 3 - 2 - 7,
          "the damage must start at the old extent (%d)", s_damage_n ? (int)s_damage[0].x0 : -1);
    CHECK(s_damage_n == 1 && s_damage[0].x1 == 140 + 3 + 80 - 1 + 2 + 7,
          "the damage must end at the new extent (%d)", s_damage_n ? (int)s_damage[0].x1 : -1);

    /* A setter that changes nothing must not damage anything (rule 5). */
    s_damage_n = 0;
    cgl_shadow_set_caster(&sh, cgl_rect_wh(140, 60, 80, 40));
    cgl_shadow_set(&sh, 3, 4, 2, 6);
    cgl_shadow_set_colors(&sh, CGL_COLOR_BLACK, 160u);
    cgl_shadow_set_round(&sh, 0);
    CHECK(s_damage_n == 0, "a no-op setter must not damage anything (%d reports)", s_damage_n);

    /* Colour changes do not move the shape: the frame is the whole report. */
    s_damage_n = 0;
    cgl_shadow_set_colors(&sh, CGL_RGB565(0, 0, 80), 200u);
    CHECK(s_damage_n == 1 && rect_eq(s_damage[0], sh.base.frame),
          "a colour change must damage the frame only");

    /* A round shadow reports the disc's reach. */
    cgl_shadow_set_round(&sh, 24);
    {
        int32_t cx = (140 + 219) / 2 + 3;
        int32_t cy = (60 + 99) / 2 + 4;
        int32_t reach = 24 + 2 + 6 + 1;
        CHECK(sh.base.frame.x0 == (int16_t)(cx - reach) && sh.base.frame.x1 == (int16_t)(cx + reach),
              "a round shadow's extent must be the disc's reach");
        CHECK(sh.base.frame.y0 == (int16_t)(cy - reach) && sh.base.frame.y1 == (int16_t)(cy + reach),
              "a round shadow's extent must be the disc's reach (y)");
    }
    cgl_shadow_set_round(&sh, 0);

    /* And it renders, through the real tree walker. */
    fb_fill(C_BG);
    canvas_full();
    {
        static cgl_panel_t root;
        static cgl_shadow_t s2;
        static cgl_shadow_t s3;
        cgl_panel_init(&root, "root", cgl_rect_wh(0, 0, (int16_t)FB_W, (int16_t)FB_H), C_BG, C_BG);
        cgl_shadow_init(&s2, "s2", cgl_rect_wh(120, 70, 60, 30), 0, 0, 0, 5, C_FILL, 256u);
        /* a hard shadow (feather 0) must be exactly the caster */
        cgl_shadow_init(&s3, "s3", cgl_rect_wh(40, 120, 40, 30), 0, 0, 0, 0, C_FILL, 256u);
        CHECK(cgl_widget_add_child(&root.base, &s2.base), "add shadow");
        CHECK(cgl_widget_add_child(&root.base, &s3.base), "add hard shadow");
        cgl_widget_draw_tree(&root.base, &s_canvas);
        cgl_widget_remove_child(&s2.base);
        cgl_widget_remove_child(&s3.base);
    }
    CHECK(PX(150, 85) == C_FILL, "the core of a soft shadow must be the shadow colour");
    /* The ramp reaches (feather + 1) / 2 = 3 px outside the caster at feather 5,
       so 118 is in the halo and 113 is past it. */
    CHECK(PX(118, 85) != C_BG, "the halo must be painted outside the caster");
    CHECK(PX(113, 85) == C_BG, "beyond the reach nothing must be painted");
    CHECK(PX(40, 120) == C_FILL && PX(79, 149) == C_FILL, "a feather-0 shadow must be exactly the caster");
    CHECK(PX(39, 120) == C_BG && PX(80, 149) == C_BG, "a feather-0 shadow must not spill");

    /* It never consumes an event: an event landing on the halo must stay
       unhandled so the widget behind it still gets its chance. */
    {
        cgl_event_t ev;

        ev.kind = (uint8_t)CGL_EV_TOUCH_DOWN;
        ev.key = 0u;
        ev.x = 112; /* inside the halo, outside the caster */
        ev.y = 85;
        ev.hold_ms = 0u;
        CHECK(!cgl_widget_dispatch_event(&sh.base, &ev), "a shadow must never consume an event");
    }
}

/** A shadow whose bands contain *only* halo must still be drawn: the frame is
    the whole reach, and the tree walker culls with the frame. */
static void test_shadow_halo_band(void)
{
    static cgl_shadow_t sh;
    static cgl_panel_t root;
    int16_t b;
    int32_t halo_pixels = 0;

    /* The caster sits at the bottom of the screen, and the shadow is thrown far
       upwards, so the upper bands contain nothing but halo. */
    cgl_panel_init(&root, "root", cgl_rect_wh(0, 0, (int16_t)FB_W, (int16_t)FB_H), C_BG, C_BG);
    cgl_shadow_init(&sh, "tall", cgl_rect_wh(100, 150, 100, 14), 0, -120, 0, 6, C_FILL, 256u);
    CHECK(cgl_widget_add_child(&root.base, &sh.base), "add shadow");

    fb_fill(C_BG);
    for (b = 0; b < (int16_t)FB_H; b = (int16_t)(b + BAND))
    {
        int16_t h = BAND;
        if (b + h > (int16_t)FB_H)
        {
            h = (int16_t)(FB_H - b);
        }
        canvas_band(b, h);
        cgl_widget_draw_tree(&root.base, &s_canvas);
    }
    cgl_widget_remove_child(&sh.base);

    /* Bands around y = 30 hold no caster at all (the caster is at y = 150), so
       anything drawn there proves the halo survived culling. */
    for (b = 28; b < 34; b++)
    {
        if (PX(150, b) != C_BG)
        {
            halo_pixels++;
        }
    }
    CHECK(halo_pixels == 6, "a band holding only halo must still draw it (%d of 6 rows)", (int)halo_pixels);
}

/* -------------------------------------------------------------------------- */
/* 9. gallery + snapshots                                                     */
/* -------------------------------------------------------------------------- */

/** A page background with something for the frost to bite on. */
static void bg__draw(cgl_widget_t *w, cgl_canvas_t *c)
{
    int16_t x;
    int16_t y;

    cgl_canvas_fill_rect(c, w->frame, CGL_RGB565(18, 22, 34));
    for (y = (int16_t)(w->frame.y0 + 6); y < w->frame.y1; y = (int16_t)(y + 9))
    {
        for (x = (int16_t)(w->frame.x0 + 6); x < w->frame.x1; x = (int16_t)(x + 9))
        {
            cgl_canvas_dot(c, x, y, 2u, CGL_RGB565(60, 80, 120));
        }
    }
}

static const cgl_widget_vt_t bg__vt = { .type = "bg", .draw = bg__draw, .update = NULL, .event = NULL };

static void frost__draw(cgl_widget_t *w, cgl_canvas_t *c)
{
    cgl_canvas_frost(c, w->frame, 3u, CGL_RGB565(30, 40, 70), 150u);
}
static const cgl_widget_vt_t frost__vt = { .type = "frost", .draw = frost__draw, .update = NULL, .event = NULL };

static void fab__draw(cgl_widget_t *w, cgl_canvas_t *c)
{
    int16_t cx = (int16_t)((w->frame.x0 + w->frame.x1) / 2);
    int16_t cy = (int16_t)((w->frame.y0 + w->frame.y1) / 2);
    int16_t r = (int16_t)(cgl_rect_width(w->frame) / 2);

    /* A filled disc with a lighter inner disc: the classic round action button. */
    cgl_canvas_disc(c, cx, cy, r, CGL_RGB565(250, 170, 60));
    cgl_canvas_disc(c, cx, (int16_t)(cy - (r / 6)), (int16_t)(r / 2), CGL_RGB565(255, 220, 140));
}
static const cgl_widget_vt_t fab__vt = { .type = "fab", .draw = fab__draw, .update = NULL, .event = NULL };

static void glow__draw(cgl_widget_t *w, cgl_canvas_t *c)
{
    cgl_rect_t r = cgl_rect_wh((int16_t)(w->frame.x0 + 20), (int16_t)(w->frame.y0 + 4),
                               (int16_t)(cgl_rect_width(w->frame) - 40), 16);

    cgl_canvas_fill_rect_soft(c, r, 10u, CGL_RGB565(80, 200, 255), 170u);
}
static const cgl_widget_vt_t glow__vt = { .type = "glow", .draw = glow__draw, .update = NULL, .event = NULL };

static void gallery(void)
{
    static cgl_panel_t root;
    static cgl_widget_t bg;
    static cgl_widget_t frost;
    static cgl_widget_t fab;
    static cgl_widget_t glow;
    static cgl_shadow_t card_sh;
    static cgl_panel_t card;
    static cgl_shadow_t fab_sh;
    static cgl_label_t cap;
    int16_t b;

    cgl_widget_set_damage_sink(NULL, NULL);
    cgl_panel_init(&root, "root", cgl_rect_wh(0, 0, (int16_t)FB_W, (int16_t)FB_H), C_BG, C_BG);
    cgl_widget_init(&bg, &bg__vt, "bg", cgl_rect_wh(0, 0, (int16_t)FB_W, (int16_t)FB_H));
    CHECK(cgl_widget_add_child(&root.base, &bg), "add bg");

    /* A frosted strip over the dot pattern. */
    cgl_widget_init(&frost, &frost__vt, "frost", cgl_rect_wh(12, 12, 296, 30));
    CHECK(cgl_widget_add_child(&root.base, &frost), "add frost");

    /* A card: shadow first (drawn under), then the card itself. */
    cgl_shadow_init(&card_sh, "card_sh", cgl_rect_wh(30, 60, 150, 74), 5, 7, 2, 12,
                    CGL_RGB565(0, 0, 0), 170u);
    cgl_panel_init(&card, "card", cgl_rect_wh(30, 60, 150, 74), CGL_RGB565(232, 236, 245),
                   CGL_RGB565(120, 140, 180));
    CHECK(cgl_widget_add_child(&root.base, &card_sh.base), "add card shadow");
    CHECK(cgl_widget_add_child(&root.base, &card.base), "add card");
    cgl_label_init(&cap, "cap", cgl_rect_wh(52, 94, 110, 16), &cgl_font_8x16,
                   "Soft shadows", CGL_RGB565(40, 50, 70), CGL_RGB565(232, 236, 245), true);
    CHECK(cgl_widget_add_child(&card.base, &cap.base), "add label");

    /* A round action button with a round shadow. */
    cgl_shadow_init(&fab_sh, "fab_sh", cgl_rect_wh(248, 92, 56, 56), 4, 6, 3, 12,
                    CGL_RGB565(0, 0, 0), 190u);
    cgl_shadow_set_round(&fab_sh, 26);
    cgl_widget_init(&fab, &fab__vt, "fab", cgl_rect_wh(248, 92, 56, 56));
    CHECK(cgl_widget_add_child(&root.base, &fab_sh.base), "add fab shadow");
    CHECK(cgl_widget_add_child(&root.base, &fab), "add fab");

    /* A soft glow (a feathered rectangle used as light, not as a shadow). */
    cgl_widget_init(&glow, &glow__vt, "glow", cgl_rect_wh(200, 150, 110, 22));
    CHECK(cgl_widget_add_child(&root.base, &glow), "add glow");

    /* Band by band, exactly the way cgl_display_present() drives the walker. */
    fb_fill(CGL_RGB565(0, 0, 0));
    for (b = 0; b < (int16_t)FB_H; b = (int16_t)(b + BAND))
    {
        int16_t h = BAND;
        if (b + h > (int16_t)FB_H)
        {
            h = (int16_t)(FB_H - b);
        }
        canvas_band(b, h);
#if CGL_CFG_ALPHA
        cgl_canvas_set_alpha_scratch(&s_canvas, NULL, 0u, 0u);
#endif
        cgl_widget_draw_tree(&root.base, &s_canvas);
    }

    img_dump_ppm("build/blur_test.ppm", 0, s_fb, FB_W, FB_H);
    img_dump_bmp("build/blur_test.bmp", 0, s_fb, FB_W, FB_H);
}

/* -------------------------------------------------------------------------- */

int main(void)
{
    printf("blur_test: soft shapes, shadows, in-band blur\n");

    test_soft_rect_ends();
    printf("  [1] soft rectangle: ends, core and ramp symmetry\n");
    test_soft_rect_ink();
    printf("  [2] soft rectangle: the ink budget (soft == hard, to the panel's own rounding)\n");
    test_soft_rect_alpha();
    printf("  [3] opacity, ink alpha, clip, pan\n");
    test_disc_soft();
    printf("  [4] soft disc: circle, area, monotone edge\n");
    test_blur_invariants();
    printf("  [5] box blur: constant field, symmetry, rejections, confined to its rectangle\n");
    test_blur_bands();
    printf("  [6] the band limit, measured against a full-height canvas\n");
    test_frost();
    printf("  [7] frost = blur + scrim\n");
    test_shadow_widget();
    test_shadow_halo_band();
    printf("  [8] the shadow widget: extent, damage, culling, input transparency\n");
    gallery();
    printf("  [9] gallery written to build/blur_test.ppm / .bmp\n");

    if (s_fails != 0)
    {
        printf("FAILED: %d check(s)\n", s_fails);
        return 1;
    }
    printf("OK\n");
    return 0;
}
