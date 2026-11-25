// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    icon_host_test.c
  * @brief   Spec of the tintable 1-bit icon (src/core/cgl_icon.c).
  *
  *  An icon is the one widget whose whole job is a **bit order**, so that is the
  *  first thing measured here rather than the last: a mask read with the wrong bit
  *  order, or with the wrong bytes-per-row stride, still draws *a* glyph, and a
  *  picture of it looks like an icon. The test therefore lights an unmistakably
  *  asymmetric shape (an "L") and asserts specific pixels are ink and specific
  *  ones are not -- a mirror in x, a mirror in y and a transpose each light a
  *  different corner of the frame, and all three are checked.
  *
  *  The claims, in order:
  *
  *    1. bit 0 of each mask byte is the **left-most** pixel, and the bytes-per-row
  *       stride is honoured (a 12 px wide mask exercises two bytes per row);
  *    2. **self-clearing**: every pixel of the frame is painted (no sentinel
  *       survives inside it) and nothing outside it is touched;
  *    3. `scale` is a whole number of pixels per mask pixel -- the ink area is
  *       exactly `set_bits * scale^2`, not "about";
  *    4. alignment puts the glyph's left edge where it says, and a glyph wider
  *       than its frame is clamped to the frame's left edge rather than centred
  *       off it;
  *    5. `disabled` is exactly the framework's own disabled mix
  *       (`cgl_color_lerp_q8(fg, bg, 96)`), so "dimmed" means one thing across
  *       cgl_button / cgl_toggle / cgl_icon;
  *    6. an out-of-range `scale` is refused **and counted**, and a setter that
  *       changes nothing does not report damage;
  *    7. `cgl_icon_draw_mask()` is a primitive: it honours the canvas clip, which
  *       is what lets a list clip a row.
  *
  *  Build & run
  *  -----------
  *      cmake -B build/host -DCYTGL_BUILD_TESTS=ON
  *      cmake --build build/host
  *      ctest --test-dir build/host -R icon_test --output-on-failure
  *
  *  Writes build/icon_test.ppm / .bmp: the same glyph at three scales, three
  *  alignments, enabled and disabled.
  ******************************************************************************
  */
#include <stdio.h>

#include <cytgl/cgl_icon.h>
#include <cytgl/cytgl_config.h>
#include "test_image_out.h"

#define FB_W CGL_CFG_SCREEN_W
#define FB_H CGL_CFG_SCREEN_H

#define PX(x, y) s_fb[((int32_t)(y) * (int32_t)FB_W) + (int32_t)(x)]

#define C_BG CGL_RGB565(16, 18, 24)
#define C_FG CGL_RGB565(238, 232, 213)
#define C_OUT CGL_RGB565(0, 255, 0) /* sentinel */

#define IC_X 60
#define IC_Y 40
#define IC_W 24
#define IC_H 24

/**
 * An 8 x 8 "L": the left column plus the bottom row.
 *
 * Chosen for what it *cannot* be confused with. A mirrored reading lights the
 * right column instead of the left; a flipped row order lights the top row solid;
 * a transposed one lights the top row plus the right column. Each of those puts
 * ink where this mask says there is none, and every one of them is asserted below.
 */
static const uint8_t M8[8] = {
    0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0xFFu,
};

/** The number of set bits in M8: the left column (8) plus the bottom row (8), sharing their corner. */
#define M8_BITS 15

/** 12 x 2, i.e. **two bytes per row**: lit at (0,0) and (11,1) only. */
static const uint8_t M12[4] = {
    0x01u, 0x00u, /* row 0: column 0            */
    0x00u, 0x08u, /* row 1: column 8 + 3 = 11   */
};

/** A solid 8 x 8: used where the question is the clip and not the shape. */
static const uint8_t MSOLID[8] = {
    0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu, 0xFFu,
};

static const cgl_icon_mask_t MASK8 = { 8u, 8u, 8u, M8 };
static const cgl_icon_mask_t MASK12 = { 12u, 2u, 4u, M12 };
static const cgl_icon_mask_t SOLID8 = { 8u, 8u, 8u, MSOLID };

static cgl_color_t s_fb[FB_W * FB_H];
static cgl_canvas_t s_canvas;
static cgl_icon_t s_ic;

static int s_fails = 0;
static uint32_t s_damage = 0u;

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

static void damage_sink(cgl_rect_t r, void *user)
{
    (void)r;
    (void)user;
    s_damage++;
}

static cgl_rect_t frame(void)
{
    return cgl_rect_wh(IC_X, IC_Y, IC_W, IC_H);
}

static void icon_begin(const cgl_icon_mask_t *m)
{
    cgl_icon_init(&s_ic, "ic", frame(), C_FG, C_BG);
    cgl_icon_set_mask(&s_ic, m);
}

/**
 * Initialise with a frame **exactly the size of the mask**.
 *
 * This is what makes the bit-order test direct: with no slack in either axis the
 * glyph cannot be aligned or centred anywhere but the frame's own top-left corner,
 * so mask pixel (x, y) lands on frame pixel (x, y) and the assertions read as the
 * bit table itself. (The 24 x 24 frame used elsewhere centres the glyph
 * vertically -- which is right, and is checked in section 4.)
 */
static void icon_begin_exact(const cgl_icon_mask_t *m)
{
    cgl_icon_init(&s_ic, "ic", cgl_rect_wh(IC_X, IC_Y, (int16_t)m->width, (int16_t)m->height),
                  C_FG, C_BG);
    cgl_icon_set_mask(&s_ic, m);
}

/** Fill the frame with the sentinel and draw the icon over it. */
static void scene(void)
{
    int32_t i;

    for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
    {
        s_fb[i] = C_OUT;
    }
    cgl_canvas_init(&s_canvas, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);
    cgl_widget_draw_tree(&s_ic.base, &s_canvas);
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

static bool is_ink(int16_t x, int16_t y)
{
    return PX(x, y) == C_FG;
}

int main(void)
{
    printf("=== cgl_icon: a 1-bit mask, tinted and scaled ===\n");
    printf("sizeof(cgl_icon_t) = %u B,  mask %ux%u = %u B,  CGL_CFG_ICON_MAX_SCALE = %d\n\n",
           (unsigned)sizeof(cgl_icon_t), (unsigned)MASK8.width, (unsigned)MASK8.height,
           (unsigned)MASK8.bytes, (int)CGL_CFG_ICON_MAX_SCALE);

    /* ----------------------------------------------------------------------- */
    printf("== 1) Bit order: bit 0 is the left-most pixel, and rows are strided ===\n");
    /* ----------------------------------------------------------------------- */
    {
        icon_begin_exact(&MASK8);
        scene();

        CHECK(is_ink(IC_X + 0, IC_Y + 0), "the mask's (0,0) bit is the frame's top-left pixel");
        CHECK(is_ink(IC_X + 0, IC_Y + 7), "the left column is ink all the way down");
        CHECK(is_ink(IC_X + 7, IC_Y + 7), "the bottom row reaches the right edge");
        CHECK(is_ink(IC_X + 3, IC_Y + 7), "and is solid in between");
        CHECK(!is_ink(IC_X + 3, IC_Y + 3), "the middle is empty");
        CHECK(!is_ink(IC_X + 7, IC_Y + 0), "the top-right is empty (an x-mirrored mask would light it)");
        {   /* the transpose / mirror-in-y check: either would fill the whole top row */
            int16_t x;
            bool top_row_clear = true;

            for (x = 1; x < 8; x++)
            {
                if (is_ink(IC_X + x, IC_Y + 0))
                {
                    top_row_clear = false;
                }
            }
            CHECK(top_row_clear, "the top row holds only its first pixel (a transposed mask would fill it)");
        }
        CHECK(count_of(C_FG) == M8_BITS, "and the L is exactly %d pixels of ink", (int)M8_BITS);

        /* 12 px wide: two bytes per row. A reader that assumed one byte per row
           would light the wrong column of the wrong row. */
        icon_begin_exact(&MASK12);
        scene();
        CHECK(is_ink(IC_X + 0, IC_Y + 0), "a 12 px mask lights column 0 of row 0");
        CHECK(is_ink(IC_X + 11, IC_Y + 1), "and column 11 of row 1: the second byte is read");
        CHECK(!is_ink(IC_X + 3, IC_Y + 1), "row 1 is not read as row 0");
        CHECK(!is_ink(IC_X + 11, IC_Y + 0), "and the bytes are not shifted between rows");
        CHECK(count_of(C_FG) == 2, "exactly two pixels of ink");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 2) Self-clearing: the frame is fully painted, nothing outside is ===\n");
    /* ----------------------------------------------------------------------- */
    {
        int32_t sentinel_inside = 0;
        int16_t x;
        int16_t y;

        icon_begin(&MASK8);
        scene();

        for (y = IC_Y; y < (IC_Y + IC_H); y++)
        {
            for (x = IC_X; x < (IC_X + IC_W); x++)
            {
                if (PX(x, y) == C_OUT)
                {
                    sentinel_inside++;
                }
            }
        }
        CHECK(sentinel_inside == 0, "no sentinel pixel survives inside the frame (%d did)", sentinel_inside);
        CHECK(PX(IC_X - 1, IC_Y) == C_OUT, "the pixel just left of the frame is untouched");
        CHECK(PX(IC_X + IC_W, IC_Y) == C_OUT, "and just right of it");
        CHECK(PX(IC_X, IC_Y - 1) == C_OUT, "and just above it");
        CHECK(PX(IC_X, IC_Y + IC_H) == C_OUT, "and just below it");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 3) Scale is a whole number of pixels per mask pixel ===\n");
    /* ----------------------------------------------------------------------- */
    {
        uint8_t sc;

        for (sc = 1u; sc <= 3u; sc++)
        {
            const int32_t want = (int32_t)M8_BITS * (int32_t)sc * (int32_t)sc;

            icon_begin(&MASK8);
            cgl_icon_set_align(&s_ic, CGL_ALIGN_LEFT);
            cgl_icon_set_scale(&s_ic, sc);
            scene();
            printf("     scale %u: ink %d px (set bits %d x %u^2 = %d)\n",
                   (unsigned)sc, (int)count_of(C_FG), (int)M8_BITS, (unsigned)sc, (int)want);
            CHECK(count_of(C_FG) == want, "scale %u paints exactly %d pixels of ink", (unsigned)sc, (int)want);
        }
        CHECK(cgl_icon_get_scale(&s_ic) == 3u, "and the scale reads back");
        CHECK(cgl_icon_mask_w(&MASK8, 3u) == 24, "cgl_icon_mask_w() scales the width");
        CHECK(cgl_icon_mask_h(&MASK8, 3u) == 24, "and the height");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 4) Alignment, and a glyph too wide for its frame ===\n");
    /* ----------------------------------------------------------------------- */
    {
        const cgl_align_t aligns[3] = { CGL_ALIGN_LEFT, CGL_ALIGN_CENTER, CGL_ALIGN_RIGHT };
        int16_t lo[3];
        int16_t hi[3];
        int k;

        /* The ink's extent is scanned over the **whole frame**, not over one row:
           row 0 of the L is a single pixel, so a one-row scan would report the
           glyph's left edge as its right edge and pass for every alignment. */
        for (k = 0; k < 3; k++)
        {
            int16_t x;
            int16_t y;

            icon_begin(&MASK8);
            cgl_icon_set_align(&s_ic, aligns[k]);
            scene();
            lo[k] = -1;
            hi[k] = -1;
            for (y = IC_Y; y < (IC_Y + IC_H); y++)
            {
                for (x = IC_X; x < (IC_X + IC_W); x++)
                {
                    if (is_ink(x, y))
                    {
                        if (lo[k] < 0) { lo[k] = x; }
                        hi[k] = x;
                    }
                }
            }
            printf("     %s: ink x %d..%d in a %d px frame at x0 = %d\n",
                   (k == 0) ? "LEFT  " : ((k == 1) ? "CENTER" : "RIGHT "),
                   (int)lo[k], (int)hi[k], IC_W, IC_X);
        }
        CHECK((lo[0] == IC_X) && (hi[0] == (IC_X + 7)),
              "CGL_ALIGN_LEFT puts the glyph's left edge on the frame's left edge");
        CHECK((lo[2] == (IC_X + IC_W - 8)) && (hi[2] == (IC_X + IC_W - 1)),
              "CGL_ALIGN_RIGHT puts its right edge on the frame's right edge");
        /* A 24 px frame with an 8 px glyph leaves 16 px of free space, so the glyph
           starts at +8 and the odd pixel of an uneven gap goes to the right. */
        CHECK((lo[1] == (IC_X + 8)) && (hi[1] == (IC_X + 15)),
              "CGL_ALIGN_CENTER centres it exactly (free space split, remainder right)");

        /* An 8 px glyph scaled by 4 is 32 px in a 24 px frame: it must be clamped to
           the frame's left edge, not centred at a negative x. */
        icon_begin(&MASK8);
        cgl_icon_set_align(&s_ic, CGL_ALIGN_CENTER);
        cgl_icon_set_scale(&s_ic, 4u);
        scene();
        CHECK(!is_ink(IC_X - 1, IC_Y), "nothing is drawn left of the frame");
        CHECK(is_ink(IC_X, IC_Y + 3), "the glyph's left column is clamped onto the frame's left edge");
        /* The frame can hold x offsets 0..23 and y offsets 0..23 of the 32x32 glyph:
           the left column (4 px wide, all 24 rows) is in, and the bottom row (y
           offsets 28..31) is entirely out. */
        printf("     over-wide glyph: %d ink px, %d background px in the 24x24 frame\n",
               (int)count_of(C_FG), (int)count_of(C_BG));
        CHECK(count_of(C_FG) == 96, "exactly the left column of the scaled glyph is drawn (4 x 24)");
        CHECK(count_of(C_BG) == ((int32_t)(IC_W * IC_H) - 96),
              "and the rest of the frame is background: the clipped part left no trace");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 5) Disabled is the framework's own mix, exactly ===\n");
    /* ----------------------------------------------------------------------- */
    {
        const cgl_color_t want = cgl_color_lerp_q8(C_FG, C_BG, 96u);

        icon_begin(&MASK8);
        cgl_icon_set_align(&s_ic, CGL_ALIGN_LEFT);
        cgl_icon_set_disabled(&s_ic, true);
        scene();
        CHECK(cgl_icon_is_disabled(&s_ic), "the icon reports itself disabled");
        CHECK(count_of(C_FG) == 0, "nothing is painted in the full foreground colour");
        CHECK(count_of(want) == M8_BITS, "the ink is exactly cgl_color_lerp_q8(fg, bg, 96) -- %d px", (int)M8_BITS);
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 6) Refusals are counted, and a no-op setter damages nothing ===\n");
    /* ----------------------------------------------------------------------- */
    {
        const uint32_t before = cgl_icon_rejected();

        icon_begin(&MASK8);
        cgl_icon_set_scale(&s_ic, 3u);
        CHECK(cgl_icon_get_scale(&s_ic) == 3u, "a legal scale is accepted");

        cgl_icon_set_scale(&s_ic, 0u);
        CHECK(cgl_icon_get_scale(&s_ic) == 3u, "scale 0 is refused (invisible is set_visible(false))");
        cgl_icon_set_scale(&s_ic, (uint8_t)(CGL_CFG_ICON_MAX_SCALE + 1));
        CHECK(cgl_icon_get_scale(&s_ic) == 3u, "and so is one past CGL_CFG_ICON_MAX_SCALE");
        CHECK(cgl_icon_rejected() == (before + 2u), "both refusals are counted");

        /* Damage discipline: the sink counts what the setters report. */
        cgl_widget_set_damage_sink(damage_sink, NULL);
        s_damage = 0u;
        cgl_icon_set_scale(&s_ic, 3u);             /* already 3  */
        cgl_icon_set_align(&s_ic, CGL_ALIGN_CENTER); /* already centered */
        cgl_icon_set_mask(&s_ic, &MASK8);          /* same mask  */
        cgl_icon_set_colors(&s_ic, C_FG, C_BG);    /* same colours */
        cgl_icon_set_disabled(&s_ic, false);       /* already enabled */
        CHECK(s_damage == 0u,
              "five setters called with the value they already had report no damage (%u did)",
              (unsigned)s_damage);
        cgl_icon_set_scale(&s_ic, 2u);
        CHECK((s_damage == 1u) && (cgl_icon_get_scale(&s_ic) == 2u),
              "and one real change reports exactly one");
        cgl_widget_set_damage_sink(NULL, NULL);
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 7) A NULL mask, and the mask rasteriser on its own ===\n");
    /* ----------------------------------------------------------------------- */
    {
        icon_begin(NULL);
        scene();
        CHECK(count_of(C_FG) == 0, "an icon with no mask paints no ink");
        CHECK(count_of(C_BG) == (int32_t)(IC_W * IC_H), "but still clears its frame");

        /* cgl_icon_draw_mask() is a primitive: it draws exactly where it is told
           and obeys the canvas clip, which is how cgl_list confines a row. A solid
           mask is used so that "what is inside the clip" is unambiguous -- the
           question here is the clip, not the shape. */
        {
            int32_t i;
            int16_t x;
            int16_t y;

            for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
            {
                s_fb[i] = C_OUT;
            }
            cgl_canvas_init(&s_canvas, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);
            cgl_canvas_set_clip(&s_canvas, cgl_rect(100, 100, 103, 103));
            cgl_icon_draw_mask(&s_canvas, &SOLID8, 100, 100, 2u, C_FG);

            CHECK(PX(100, 100) == C_FG, "the primitive draws at the requested corner");
            CHECK(PX(103, 103) == C_FG, "up to the clip's last pixel");
            CHECK(PX(104, 100) == C_OUT, "and is cut off exactly at the clip");
            CHECK(PX(100, 104) == C_OUT, "on both axes");
            {
                int32_t ink = 0;

                for (y = 0; y < FB_H; y++)
                {
                    for (x = 0; x < FB_W; x++)
                    {
                        if (PX(x, y) == C_FG) { ink++; }
                    }
                }
                printf("     solid 8x8 at scale 2 inside a 4x4 clip: %d ink pixels\n", (int)ink);
                CHECK(ink == 16, "a solid mask clipped to 4x4 leaves exactly that 4x4 (16 px)");
            }
        }
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 8) Gallery: three scales, three alignments, enabled and disabled ===\n");
    /* ----------------------------------------------------------------------- */
    {
        int32_t i;
        cgl_icon_t row;

        for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
        {
            s_fb[i] = C_BG;
        }
        cgl_canvas_init(&s_canvas, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);

        cgl_icon_init(&row, "g1", cgl_rect_wh(20, 20, 24, 24), C_FG, C_BG);
        cgl_icon_set_mask(&row, &MASK8);
        cgl_icon_set_align(&row, CGL_ALIGN_LEFT);
        cgl_widget_draw_tree(&row.base, &s_canvas);

        cgl_icon_init(&row, "g2", cgl_rect_wh(70, 20, 24, 24), C_FG, C_BG);
        cgl_icon_set_mask(&row, &MASK8);
        cgl_icon_set_scale(&row, 2u);
        cgl_icon_set_align(&row, CGL_ALIGN_CENTER);
        cgl_widget_draw_tree(&row.base, &s_canvas);

        cgl_icon_init(&row, "g3", cgl_rect_wh(120, 12, 40, 40), C_FG, C_BG);
        cgl_icon_set_mask(&row, &MASK8);
        cgl_icon_set_scale(&row, 5u);
        cgl_icon_set_align(&row, CGL_ALIGN_CENTER);
        cgl_widget_draw_tree(&row.base, &s_canvas);

        cgl_icon_init(&row, "g4", cgl_rect_wh(200, 20, 24, 24), C_FG, C_BG);
        cgl_icon_set_mask(&row, &MASK8);
        cgl_icon_set_align(&row, CGL_ALIGN_RIGHT);
        cgl_icon_set_disabled(&row, true);
        cgl_widget_draw_tree(&row.base, &s_canvas);

        cgl_icon_init(&row, "g5", cgl_rect_wh(250, 20, 24, 24), C_FG, C_BG);
        cgl_icon_set_mask(&row, &MASK12);
        cgl_icon_set_align(&row, CGL_ALIGN_CENTER);
        cgl_icon_set_disabled(&row, true);
        cgl_icon_set_disabled(&row, false);
        cgl_widget_draw_tree(&row.base, &s_canvas);

        img_dump_ppm("build/icon_test.ppm", 0, s_fb, FB_W, FB_H);
        img_dump_bmp("build/icon_test.bmp", 0, s_fb, FB_W, FB_H);
        printf("     wrote build/icon_test.ppm / .bmp\n");
    }

    printf("\n%s (%d failing check(s))\n", (s_fails == 0) ? "PASS" : "FAIL", s_fails);
    return (s_fails == 0) ? 0 : 1;
}
