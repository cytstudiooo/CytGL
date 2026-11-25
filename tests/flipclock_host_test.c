// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    flipclock_host_test.c
  * @brief   The split-flap clock page, measured rather than photographed.
  *
  *  What this suite is here to protect
  *  ----------------------------------
  *  1. **The turn is a function of the step count and nothing else.** The angle ->
  *     cosine map, its monotonicity, its two exact endpoints (+256 and -256) and
  *     the fact that the duration in milliseconds is the number of steps times the
  *     framework's fixed step.
  *  2. **The picture at both ends of the turn *is* the resting picture.** A flip
  *     that starts one row off the digit it is leaving, or lands one row short of
  *     the digit it is arriving at, is the classic seam of a hand written flip
  *     animation -- and it is measurable, so it is measured here (section E),
  *     pixel for pixel, rather than eyeballed in a snapshot.
  *  3. **The layout**, including that the page's geometry macros and the dot matrix
  *     font really are the same size.
  *  4. **The state machine over real frames**: which digits turn when the second
  *     rolls, that a turn is exactly `FLIP_STEPS` steps long, that a covered page
  *     stops receiving steps, and that the clock keeps running while it is covered.
  *  5. **The damage**: a single digit turning repaints that digit and nothing else.
  *
  *  Compiled twice, exactly like `clock_host_test.c`: the default build shows 24
  *  hour time and asserts 00..23, and `flipclock_12h_test` compiles the same file
  *  with `-DFLIP_HOUR_MODE=FLIP_HOUR_12` and asserts the 12 hour table instead. The
  *  rest of the file has to keep passing unchanged in both.
  ******************************************************************************
  */
#include <stdio.h>
#include <string.h>

#include <cytgl/cgl_display.h>
#include <cytgl/cgl_screen.h>
#include <cytgl/cgl_page.h>
#include <cytgl/cgl_font.h>

#include "app_page_flipclock.h"

#define HOUR_12_MODE (FLIP_HOUR_MODE == FLIP_HOUR_12)

static int s_fails = 0;

#define CHECK(cond, ...)                                  \
    do                                                    \
    {                                                     \
        if (!(cond))                                      \
        {                                                 \
            s_fails++;                                    \
            printf("  FAIL: ");                           \
            printf(__VA_ARGS__);                          \
            printf("   [%s:%d]\n", __FILE__, __LINE__);   \
        }                                                 \
    } while (0)

/* -------------------------------------------------------------------------- */
/* Harness: a mock panel, a real screen, the real page                        */
/* -------------------------------------------------------------------------- */

static cgl_color_t s_framebuffer[CGL_CFG_SCREEN_W * CGL_CFG_SCREEN_H];
static uint16_t s_row;
static uint16_t s_col;

static int mock__init(void *ctx) { (void)ctx; return 0; }

static void mock__set_window(void *ctx, uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    (void)ctx;
    (void)x1;
    (void)y1;
    s_col = x0;
    s_row = y0;
}

static void mock__write_pixels(void *ctx, const cgl_color_t *px, uint32_t count)
{
    uint32_t i;

    (void)ctx;
    for (i = 0u; i < count; i++)
    {
        if ((s_row < CGL_CFG_SCREEN_H) && (s_col < CGL_CFG_SCREEN_W))
        {
            s_framebuffer[((uint32_t)s_row * CGL_CFG_SCREEN_W) + s_col] = px[i];
        }
        s_col++;
        if (s_col >= CGL_CFG_SCREEN_W)
        {
            s_col = 0u;
            s_row++;
        }
    }
}

static void mock__wait_idle(void *ctx) { (void)ctx; }
static void mock__backlight(void *ctx, uint8_t p) { (void)ctx; (void)p; }

static const cgl_display_drv_t s_mock_drv = {
    "mock", mock__init, mock__set_window, mock__write_pixels, mock__wait_idle, mock__backlight,
    CGL_CFG_SCREEN_W, CGL_CFG_SCREEN_H,
};

static cgl_display_t s_display;
static cgl_screen_t s_screen;
static cgl_page_nav_t s_nav;
static app_page_flipclock_t s_flip;
static app_links_t s_links;
static cgl_page_ctx_t s_ctx;

/** Drive n frames at the firmware cadence. */
static void run(int n)
{
    int i;

    for (i = 0; i < n; i++)
    {
        cgl_screen_frame(&s_screen, CGL_CFG_CLOCK_STEP_MS);
    }
}

/** Turn every digit back to rest on `h:m:s`, deterministically.
 *
 *  The set is parked and applied at the next frame; the digits then turn to it and
 *  are given `FLIP_STEPS + 2` frames to land, which is 512 ms -- comfortably inside
 *  the second the reading is anchored at, so the phase cannot roll over while the
 *  helper waits. */
static void anchor_at(uint8_t h, uint8_t m, uint8_t s)
{
    app_page_flipclock_set_time(&s_flip, h, m, s);
    run(1);
    run(FLIP_STEPS + 2);
}

/** What the page should show for a reading -- restated here, from the two macros,
    so that a change in the page has to be a change in this file too. */
static void expected_digits(uint8_t h, uint8_t m, uint8_t s, uint8_t *out)
{
    uint8_t hh = h;

    (void)m;
    (void)s;
#if HOUR_12_MODE
    hh = app_page_flipclock_hour12(h);
#endif
    out[0] = (uint8_t)(hh / 10u);
    out[1] = (uint8_t)(hh % 10u);
    out[2] = (uint8_t)(m / 10u);
    out[3] = (uint8_t)(m % 10u);
    out[4] = (uint8_t)(s / 10u);
    out[5] = (uint8_t)(s % 10u);
}

/** Copy one rectangle of the framebuffer out of it. */
static void capture(cgl_rect_t r, cgl_color_t *dst)
{
    int16_t y;
    int16_t x;
    uint32_t n = 0u;

    for (y = r.y0; y <= r.y1; y++)
    {
        for (x = r.x0; x <= r.x1; x++)
        {
            dst[n] = s_framebuffer[((uint32_t)y * CGL_CFG_SCREEN_W) + x];
            n++;
        }
    }
}

static int count_diff(const cgl_color_t *a, const cgl_color_t *b, int n)
{
    int i;
    int d = 0;

    for (i = 0; i < n; i++)
    {
        if (a[i] != b[i])
        {
            d++;
        }
    }
    return d;
}

/** How many pixels of ink (anything much brighter than the card face) are in r. */
static int ink_count(cgl_rect_t r)
{
    int16_t y;
    int16_t x;
    int n = 0;

    for (y = r.y0; y <= r.y1; y++)
    {
        for (x = r.x0; x <= r.x1; x++)
        {
            cgl_color_t c = s_framebuffer[((uint32_t)y * CGL_CFG_SCREEN_W) + x];
            uint32_t lum = (uint32_t)(((c >> 11) & 0x1Fu) * 3u) + (uint32_t)(((c >> 5) & 0x3Fu) * 6u) +
                           (uint32_t)((c & 0x1Fu) * 3u);

            /* COL_INK (240,244,250) is 549 by this measure, COL_CARD (34,38,47) is 81
               and the lit card edge is about 250, so 350 is "ink, not card". */
            if (lum > 350u)
            {
                n++;
            }
        }
    }
    return n;
}

/* -------------------------------------------------------------------------- */
/* A  the turn: step -> progress -> angle -> cosine                            */
/* -------------------------------------------------------------------------- */

static void test_turn_curve(void)
{
    uint8_t step;
    uint16_t prev_q8 = 0u;
    uint8_t prev_deg = 0u;
    int16_t prev_cos = 256;
    int positive = 0;
    int negative = 0;

    /* The duration the page advertises is the number of steps it runs. */
    CHECK(FLIP_ANIM_MS == ((uint32_t)FLIP_STEPS * CGL_CFG_CLOCK_STEP_MS),
          "FLIP_ANIM_MS (%u) is not FLIP_STEPS (%u) x CGL_CFG_CLOCK_STEP_MS (%u)", FLIP_ANIM_MS,
          (unsigned)FLIP_STEPS, (unsigned)CGL_CFG_CLOCK_STEP_MS);

    CHECK(app_page_flipclock_turn_q8(0u) == 0u, "the turn does not start at 0");
    CHECK(app_page_flipclock_turn_q8((uint8_t)(FLIP_STEPS - 1u)) == 256u,
          "the last step is not the whole turn (progress %u)",
          (unsigned)app_page_flipclock_turn_q8((uint8_t)(FLIP_STEPS - 1u)));
    CHECK(app_page_flipclock_turn_q8(FLIP_STEPS) == 256u, "a step past the end must clamp");
    CHECK(app_page_flipclock_turn_q8(0xFFu) == 256u, "any step past the end must clamp");

    CHECK(app_page_flipclock_turn_deg(0u) == 0u, "the angle does not start at 0 degrees");
    CHECK(app_page_flipclock_turn_deg((uint8_t)(FLIP_STEPS - 1u)) == 180u,
          "the angle does not land on 180 degrees (it is %u)",
          (unsigned)app_page_flipclock_turn_deg((uint8_t)(FLIP_STEPS - 1u)));

    CHECK(app_page_flipclock_turn_cos(0u) == 256, "cos(0 degrees) must be exactly +256, it is %d",
          (int)app_page_flipclock_turn_cos(0u));
    CHECK(app_page_flipclock_turn_cos((uint8_t)(FLIP_STEPS - 1u)) == -256,
          "cos(180 degrees) must be exactly -256, it is %d",
          (int)app_page_flipclock_turn_cos((uint8_t)(FLIP_STEPS - 1u)));

    for (step = 1u; step < FLIP_STEPS; step++)
    {
        uint16_t q8 = app_page_flipclock_turn_q8(step);
        uint8_t deg = app_page_flipclock_turn_deg(step);
        int16_t cos_q8 = app_page_flipclock_turn_cos(step);

        CHECK(q8 >= prev_q8, "the progress went backwards at step %u", (unsigned)step);
        CHECK(deg >= prev_deg, "the angle went backwards at step %u", (unsigned)step);
        CHECK(deg <= 180u, "the angle passed 180 degrees at step %u", (unsigned)step);
        CHECK(cos_q8 <= prev_cos, "the cosine is not monotonically decreasing at step %u",
              (unsigned)step);
        prev_q8 = q8;
        prev_deg = deg;
        prev_cos = cos_q8;
    }

    /* Both halves of the model are really used: some steps are front-face, some are
       back-face, and neither dominates the whole turn. */
    for (step = 0u; step < (uint8_t)(FLIP_STEPS - 1u); step++)
    {
        int16_t cos_q8 = app_page_flipclock_turn_cos(step);

        if (cos_q8 > 0)
        {
            positive++;
        }
        else if (cos_q8 < 0)
        {
            negative++;
        }
    }
    CHECK((positive >= 8) && (negative >= 8),
          "the turn spends %d steps showing the front faces and %d the back ones", positive,
          negative);
}

/* -------------------------------------------------------------------------- */
/* B  The layout, against the font it magnifies                                */
/* -------------------------------------------------------------------------- */

static void test_layout(void)
{
    flip_digit_face_t f = flip__face();
    uint8_t i;
    int16_t prev_right = -1;
    cgl_rect_t last = app_page_flipclock_cell_rect((uint8_t)(FLIP_DIGITS - 1u));

    /* The face the page draws with, and the geometry derived from it. */
    CHECK(f.w == FLIP_FACE_W, "the face is %u px wide, the macros say %u", (unsigned)f.w,
          (unsigned)FLIP_FACE_W);
    CHECK(f.h == FLIP_FACE_H, "the face is %u px tall, the macros say %u", (unsigned)f.h,
          (unsigned)FLIP_FACE_H);
    CHECK((f.h % 2u) == 0u, "a half of an odd height cell is not a half");
    CHECK(f.scale >= 1u, "a face is drawn at least life size");
    CHECK(f.bpr >= ((f.w + 7u) / 8u), "the face's row stride is too small for its width: %u < %u",
          (unsigned)f.bpr, (unsigned)((f.w + 7u) / 8u));
    CHECK(f.stride >= ((uint16_t)f.bpr * f.h), "the face's glyph stride is too small for its cell");

#if FLIP_FACE == FLIP_FACE_ASCII12
    /* The one face whose cell is not a compile-time constant: it reads the
       framework's own font object, so the macros have to be checked against it. */
    CHECK(cgl_font_12x24.width == FLIP_FACE_W, "the font is %u px wide, the face says %u",
          (unsigned)cgl_font_12x24.width, (unsigned)FLIP_FACE_W);
    CHECK(cgl_font_12x24.height == FLIP_FACE_H, "the font is %u px tall, the face says %u",
          (unsigned)cgl_font_12x24.height, (unsigned)FLIP_FACE_H);
    CHECK(cgl_font_12x24.bytes == f.stride, "the font's glyph stride is %u, the face says %u",
          (unsigned)cgl_font_12x24.bytes, (unsigned)f.stride);
    CHECK((uint16_t)('0' - cgl_font_12x24.first) == f.first, "the face's '0' index is wrong");
#else
    /* A generated face: its ink must be centred, because the hinge is the cell's
       middle row -- a digit whose ink sits three rows high would be cut unevenly. */
    CHECK(FLIP_DIGITS_BOLD40_INK_Y0 == (FLIP_DIGITS_BOLD40_H - 1 - FLIP_DIGITS_BOLD40_INK_Y1),
          "the face's ink is not centred vertically (y %d..%d of %d)",
          (int)FLIP_DIGITS_BOLD40_INK_Y0, (int)FLIP_DIGITS_BOLD40_INK_Y1,
          (int)FLIP_DIGITS_BOLD40_H);
    CHECK(((FLIP_DIGITS_BOLD40_INK_Y1 - FLIP_DIGITS_BOLD40_INK_Y0 + 1) * 2) >= FLIP_DIGITS_BOLD40_H - 2,
          "the face's ink leaves more than a pixel of slack: the cell is not tight");
    CHECK((FLIP_DIGITS_BOLD40_H % 2) == 0, "the face's cell height must be even");
#endif

    CHECK(FLIP_GLYPH_W == (FLIP_FACE_W * FLIP_FACE_SCALE), "the glyph width is not the face's, magnified");
    CHECK(FLIP_GLYPH_H == (FLIP_FACE_H * FLIP_FACE_SCALE), "the glyph height is not the face's, magnified");
    CHECK(FLIP_HALF_H == ((FLIP_GLYPH_H / 2) + FLIP_PAD_Y),
          "the half height (%d) is not the glyph's half plus the padding", (int)FLIP_HALF_H);
    CHECK(FLIP_GLYPH_W <= (FLIP_CARD_W - 2), "the glyph does not fit the card with padding");
    CHECK(FLIP_CARD_H == ((2 * FLIP_HALF_H) + FLIP_CARD_GAP),
          "the card height is not two halves plus the hinge gap");

    CHECK((FLIP_X0 >= 0) && ((FLIP_X0 + FLIP_TOTAL_W) <= CGL_CFG_SCREEN_W),
          "the six digits (%d px from x=%d) do not fit the %d px panel", (int)FLIP_TOTAL_W,
          (int)FLIP_X0, (int)CGL_CFG_SCREEN_W);
    CHECK((FLIP_Y0 >= 0) && ((FLIP_Y0 + FLIP_CARD_H) <= CGL_CFG_SCREEN_H),
          "the card block (y %d..%d) does not fit the %d px panel", (int)FLIP_Y0,
          (int)(FLIP_Y0 + FLIP_CARD_H - 1), (int)CGL_CFG_SCREEN_H);

    for (i = 0u; i < (uint8_t)FLIP_DIGITS; i++)
    {
        cgl_rect_t c = app_page_flipclock_cell_rect(i);
        cgl_rect_t top = app_page_flipclock_half_rect(i, FLIP_HALF_TOP);
        cgl_rect_t bot = app_page_flipclock_half_rect(i, FLIP_HALF_BOTTOM);

        CHECK(!cgl_rect_is_empty(c), "cell %u is empty", (unsigned)i);
        CHECK(c.x0 == flip__cell_x(i), "cell %u is not where flip__cell_x() says", (unsigned)i);
        CHECK(c.x0 > prev_right, "cell %u overlaps the one before it", (unsigned)i);
        CHECK(bot.y0 == (int16_t)(top.y1 + 1 + FLIP_CARD_GAP),
              "the two halves of cell %u are not exactly FLIP_CARD_GAP rows apart", (unsigned)i);
        CHECK(bot.y1 == c.y1, "the lower half does not end at the card's bottom");
        CHECK(top.y0 == c.y0, "the upper half does not start at the card's top");
        prev_right = c.x1;
    }
    CHECK(last.x1 == (int16_t)(FLIP_X0 + FLIP_TOTAL_W - 1),
          "the digits are not laid out with the colons between them (last edge %d, expected %d)",
          (int)last.x1, (int)(FLIP_X0 + FLIP_TOTAL_W - 1));

    /* The colons sit between the pairs, not on top of a digit. */
    for (i = 0u; i < FLIP_COLONS; i++)
    {
        cgl_rect_t col = app_page_flipclock_colon_rect(i);
        cgl_rect_t left = app_page_flipclock_cell_rect(flip__colon_after(i));
        cgl_rect_t right = app_page_flipclock_cell_rect((uint8_t)(flip__colon_after(i) + 1u));

        CHECK(col.x0 > left.x1, "colon %u overlaps the digit to its left", (unsigned)i);
        CHECK(col.x1 < right.x0, "colon %u overlaps the digit to its right", (unsigned)i);
        CHECK((col.y0 == FLIP_Y0) && (col.y1 == (int16_t)(FLIP_Y0 + FLIP_CARD_H - 1)),
              "colon %u does not span the card block", (unsigned)i);
    }
}

/* -------------------------------------------------------------------------- */
/* C  The digits a reading maps to                                             */
/* -------------------------------------------------------------------------- */

static void test_digit_mapping(void)
{
    uint8_t want[FLIP_DIGITS];
    uint8_t got[FLIP_DIGITS];
    uint8_t i;

    /* 12 hour mode is a pure table, so it is checked as one. */
    if (HOUR_12_MODE)
    {
        CHECK(app_page_flipclock_hour12(0u) == 12u, "00:00 is 12 AM, not %u",
              (unsigned)app_page_flipclock_hour12(0u));
        CHECK(app_page_flipclock_hour12(12u) == 12u, "12:00 is 12 PM, not %u",
              (unsigned)app_page_flipclock_hour12(12u));
        CHECK(app_page_flipclock_hour12(13u) == 1u, "13:00 is 1 PM");
        CHECK(app_page_flipclock_hour12(23u) == 11u, "23:00 is 11 PM");
        CHECK(app_page_flipclock_hour12(11u) == 11u, "11:00 is 11 AM");
    }
    else
    {
        CHECK(app_page_flipclock_hour12(0u) == 12u, "the 12 hour table must work in any build");
        CHECK(app_page_flipclock_hour12(13u) == 1u, "the 12 hour table must work in any build");
    }

    /* 10:09:00 -- the reading this demo boots at, and the same one the watch face
       page starts from. */
    anchor_at(10u, 9u, 0u);
    expected_digits(10u, 9u, 0u, want);
    for (i = 0u; i < (uint8_t)FLIP_DIGITS; i++)
    {
        got[i] = app_page_flipclock_digit_at(&s_flip, i);
    }
    for (i = 0u; i < (uint8_t)FLIP_DIGITS; i++)
    {
        CHECK(got[i] == want[i], "10:09:00 digit %u is %u, expected %u", (unsigned)i,
              (unsigned)got[i], (unsigned)want[i]);
    }
    CHECK(app_page_flipclock_seconds_of_day(&s_flip) == (10u * 3600u) + (9u * 60u),
          "the page's own seconds-of-day disagrees with its digits");

    /* 23:59:59 -- the last second of the day, and the widest reading: in 12 hour
       mode it is 11:59 PM, in 24 hour mode 23:59. */
    anchor_at(23u, 59u, 59u);
    expected_digits(23u, 59u, 59u, want);
    for (i = 0u; i < (uint8_t)FLIP_DIGITS; i++)
    {
        CHECK(app_page_flipclock_digit_at(&s_flip, i) == want[i],
              "23:59:59 digit %u is %u, expected %u", (unsigned)i,
              (unsigned)app_page_flipclock_digit_at(&s_flip, i), (unsigned)want[i]);
    }

    /* Out of range values are reduced rather than drawn: the setters are the RTC
       hook, and an RTC that hands over 25:70:70 is a caller's bug this page must
       not turn into garbage on the panel. 25 % 24 = 1, 70 % 60 = 10. */
    anchor_at(25u, 70u, 70u);
    CHECK(app_page_flipclock_seconds_of_day(&s_flip) == (1u * 3600u) + (10u * 60u) + 10u,
          "25:70:70 did not reduce to 01:10:10 (got %u)", (unsigned)app_page_flipclock_seconds_of_day(&s_flip));

    /* A reading that is not a whole second still shows the second it is inside. */
    app_page_flipclock_set_time(&s_flip, 8u, 30u, 15u);
    run(1);
    run(10); /* 160 ms in */
    CHECK(app_page_flipclock_seconds_of_day(&s_flip) == (8u * 3600u) + (30u * 60u) + 15u,
          "the reading moved inside its own second (it is %u)",
          (unsigned)app_page_flipclock_seconds_of_day(&s_flip));
}

/* -------------------------------------------------------------------------- */
/* D  The state machine over real frames                                       */
/* -------------------------------------------------------------------------- */

static void test_second_boundary(void)
{
    uint8_t i;
    int moving;

    /* Anchored at :00 with the entrance long finished (anchor_at waits it out). */
    anchor_at(10u, 9u, 0u);
    for (i = 0u; i < (uint8_t)FLIP_DIGITS; i++)
    {
        CHECK(!app_page_flipclock_turning(&s_flip, i), "digit %u is still turning after the wait",
              (unsigned)i);
        CHECK(app_page_flipclock_turn_step(&s_flip, i) == FLIP_STEPS,
              "digit %u is not at rest at FLIP_STEPS", (unsigned)i);
    }

    /* The second rolls: **only** the units digit may start turning. */
    for (i = 0u; i < 70u; i++)
    {
        run(1);
        if (app_page_flipclock_turning(&s_flip, 5u))
        {
            break;
        }
    }
    CHECK(app_page_flipclock_turning(&s_flip, 5u), "the seconds unit never started turning");
    CHECK(app_page_flipclock_turn_step(&s_flip, 5u) == 0u,
          "the turn did not start at step 0 (it is %u)",
          (unsigned)app_page_flipclock_turn_step(&s_flip, 5u));
    moving = 0;
    for (i = 0u; i < (uint8_t)FLIP_DIGITS; i++)
    {
        if (app_page_flipclock_turning(&s_flip, i))
        {
            moving++;
        }
    }
    CHECK(moving == 1, "%d digits turned at the second boundary, expected exactly the unit", moving);
    CHECK(app_page_flipclock_digit_arriving(&s_flip, 5u) == 1u,
          "the seconds unit is arriving at %u, expected 1",
          (unsigned)app_page_flipclock_digit_arriving(&s_flip, 5u));
    CHECK(app_page_flipclock_digit_at(&s_flip, 5u) == 1u,
          "a turning digit must read as the one it is arriving at");

    /* It is exactly FLIP_STEPS steps long: the frame the turn starts on is step 0,
       so after FLIP_STEPS - 1 more frames it is drawing its last step (the whole
       quarter turn) and only the next frame retires it. */
    run(FLIP_STEPS - 1);
    CHECK(app_page_flipclock_turning(&s_flip, 5u),
          "the turn ended early (step %u of %u)",
          (unsigned)app_page_flipclock_turn_step(&s_flip, 5u), (unsigned)FLIP_STEPS);
    CHECK(app_page_flipclock_turn_step(&s_flip, 5u) == (uint8_t)(FLIP_STEPS - 1u),
          "the last drawn step is %u, expected %u",
          (unsigned)app_page_flipclock_turn_step(&s_flip, 5u), (unsigned)(FLIP_STEPS - 1u));
    run(1);
    CHECK(!app_page_flipclock_turning(&s_flip, 5u), "the turn did not land after FLIP_STEPS steps");
    CHECK(app_page_flipclock_turn_step(&s_flip, 5u) == FLIP_STEPS, "the landed step is not FLIP_STEPS");
    CHECK(app_page_flipclock_digit_at(&s_flip, 5u) == 1u, "the digit did not become 1");

    /* :09 -> :10: the tens turn with the units, and the minutes still do not. */
    anchor_at(10u, 9u, 9u);
    for (i = 0u; i < 70u; i++)
    {
        run(1);
        if (app_page_flipclock_turning(&s_flip, 4u))
        {
            break;
        }
    }
    CHECK(app_page_flipclock_turning(&s_flip, 4u), "the tens of seconds never turned at :09 -> :10");
    CHECK(app_page_flipclock_turning(&s_flip, 5u), "the units did not turn with the tens");
    CHECK(!app_page_flipclock_turning(&s_flip, 3u), "the minutes turned at the second boundary");
    CHECK(app_page_flipclock_digit_arriving(&s_flip, 4u) == 1u, "the tens are not arriving at 1");
    CHECK(app_page_flipclock_digit_arriving(&s_flip, 5u) == 0u, "the units are not arriving at 0");
}

static void test_flip_all(void)
{
    uint8_t i;
    uint8_t want[FLIP_DIGITS];
    uint32_t sod;
    int moving;

    anchor_at(5u, 4u, 0u);
    app_page_flipclock_flip_all(&s_flip);
    run(1);

    moving = 0;
    for (i = 0u; i < (uint8_t)FLIP_DIGITS; i++)
    {
        if (app_page_flipclock_turning(&s_flip, i))
        {
            moving++;
        }
    }
    CHECK(moving == (int)FLIP_DIGITS, "flip_all turned %d of %d digits", moving,
          (unsigned)FLIP_DIGITS);

    /* ... and they all land together: the five digits that the second boundary
       cannot touch (only the units change on the next second) must be at rest and
       showing what the page's own clock says, and the units must be arriving at it.
       The exact second the turn retires on is checked in test_second_boundary(); here
       the point is that six cards that started together also finish together. */
    run(FLIP_STEPS + 1);
    sod = app_page_flipclock_seconds_of_day(&s_flip);
    expected_digits((uint8_t)(sod / 3600u), (uint8_t)((sod / 60u) % 60u), (uint8_t)(sod % 60u), want);
    for (i = 0u; i < (uint8_t)(FLIP_DIGITS - 1u); i++)
    {
        CHECK(!app_page_flipclock_turning(&s_flip, i), "digit %u did not land after flip_all",
              (unsigned)i);
        CHECK(app_page_flipclock_digit_at(&s_flip, i) == want[i],
              "after flip_all digit %u shows %u, its own clock says %u", (unsigned)i,
              (unsigned)app_page_flipclock_digit_at(&s_flip, i), (unsigned)want[i]);
    }
    CHECK(app_page_flipclock_digit_at(&s_flip, 5u) == want[5],
          "after flip_all the units show %u, the clock says %u",
          (unsigned)app_page_flipclock_digit_at(&s_flip, 5u), (unsigned)want[5]);
}

/**
 * A covered page stops receiving steps -- the framework's contract (see
 * `cgl_page_vt_t::on_step`), and the reason this page's own counters exist at all.
 *
 * The time, on the other hand, is **not lost**: it is derived from the global frame
 * clock rather than accumulated here, so when the page comes back its reading has
 * moved on by the whole time it was covered. That is what the second half of this
 * test measures, and it is the same property `clock_host_test.c` measures for the
 * watch face.
 */
static void test_covered_page(void)
{
    static cgl_page_t cover;
    static const cgl_page_vt_t cover_vt = {
        .type = "cover", .on_create = NULL, .on_destroy = NULL, .on_enter = NULL, .on_exit = NULL,
        .on_pause = NULL, .on_resume = NULL, .on_step = NULL, .on_frame = NULL, .on_event = NULL,
    };
    uint32_t steps_before;
    uint32_t sod_before;
    const int covered_frames = 2 * (int)(CGL_CLOCK_MS_PER_S / CGL_CFG_CLOCK_STEP_MS);

    /* A page that draws nothing, pushed on top of the flip clock. */
    anchor_at(10u, 9u, 0u);
    sod_before = app_page_flipclock_seconds_of_day(&s_flip);
    steps_before = app_page_flipclock_steps(&s_flip);

    cgl_page_init(&cover, &cover_vt, "cover", NULL);
    CHECK(cgl_page_nav_push(&s_nav, &cover), "the covering page could not be pushed");
    run(covered_frames);

    CHECK(app_page_flipclock_steps(&s_flip) == steps_before,
          "a covered page received %u logical steps",
          (unsigned)(app_page_flipclock_steps(&s_flip) - steps_before));

    CHECK(cgl_page_nav_back(&s_nav), "the covering page could not be popped");
    run(2);
    CHECK(app_page_flipclock_frames(&s_flip) > 0u, "the page received no frames after returning");
    CHECK(app_page_flipclock_seconds_of_day(&s_flip) == (sod_before + 2u),
          "the clock stopped while the page was covered (%u -> %u)", (unsigned)sod_before,
          (unsigned)app_page_flipclock_seconds_of_day(&s_flip));
}

/* -------------------------------------------------------------------------- */
/* E  The picture at both ends of the turn is the resting picture               */
/* -------------------------------------------------------------------------- */

/**
 * The seam test, and the reason the turn's progress is stretched over
 * `FLIP_STEPS - 1` intervals.
 *
 * Captures the card of the seconds unit at rest on `D`, turns it to `D+1` and
 * compares: the frame the turn starts on must be **pixel for pixel** the resting
 * `D` picture, and the frame the turn lands on must be pixel for pixel the resting
 * `D+1` picture. Anything in between is allowed to be anything at all.
 */
static void test_endpoints_are_exact(void)
{
    static cgl_color_t rest_from[FLIP_CARD_W * FLIP_CARD_H];
    static cgl_color_t rest_to[FLIP_CARD_W * FLIP_CARD_H];
    static cgl_color_t shot[FLIP_CARD_W * FLIP_CARD_H];
    cgl_rect_t card = app_page_flipclock_cell_rect(5u);
    uint8_t i;
    int started = 0;

    /* Resting on 10:09:00 -- capture the units card. */
    anchor_at(10u, 9u, 0u);
    capture(card, rest_from);

    /* The next second starts the units' turn; the frame it starts on is step 0. */
    for (i = 0u; i < 70u; i++)
    {
        run(1);
        if (app_page_flipclock_turning(&s_flip, 5u))
        {
            started = 1;
            break;
        }
    }
    CHECK(started, "the second never rolled, so the endpoints cannot be compared");
    capture(card, shot);
    CHECK(count_diff(rest_from, shot, (int)(FLIP_CARD_W * FLIP_CARD_H)) == 0,
          "the frame a turn starts on is not the resting card: %d pixels differ",
          count_diff(rest_from, shot, (int)(FLIP_CARD_W * FLIP_CARD_H)));

    /* Through the turn ... */
    run(FLIP_STEPS - 1);
    CHECK(app_page_flipclock_turning(&s_flip, 5u), "the turn ended before its last step");

    /* ... the last drawn step must be the whole turn already ... */
    capture(card, shot);
    run(1);
    CHECK(!app_page_flipclock_turning(&s_flip, 5u), "the turn did not land");
    capture(card, rest_to);
    CHECK(count_diff(shot, rest_to, (int)(FLIP_CARD_W * FLIP_CARD_H)) == 0,
          "the last drawn frame is not the landed card: %d pixels differ",
          count_diff(shot, rest_to, (int)(FLIP_CARD_W * FLIP_CARD_H)));

    /* ... and it must differ from where the turn started, or the flip drew nothing. */
    CHECK(count_diff(rest_from, rest_to, (int)(FLIP_CARD_W * FLIP_CARD_H)) > 0,
          "the card did not change at all between the two digits");
}

/** The card really is a card: it has ink in it, the hinge gap has none, and
    something is drawn in the upper half at every point of the turn. */
static void test_card_is_drawn(void)
{
    cgl_rect_t card = app_page_flipclock_cell_rect(5u);
    cgl_rect_t top = app_page_flipclock_half_rect(5u, FLIP_HALF_TOP);
    cgl_rect_t bot = app_page_flipclock_half_rect(5u, FLIP_HALF_BOTTOM);
    cgl_rect_t gap = cgl_rect(card.x0, (int16_t)(top.y1 + 1), card.x1, (int16_t)(bot.y0 - 1));
    uint8_t i;
    int seen_ink_top = 0;
    int seen_ink_bot = 0;

    anchor_at(10u, 9u, 0u);
    CHECK(ink_count(card) > 100, "the resting card has almost no ink (%d px)", ink_count(card));
    CHECK(ink_count(gap) == 0, "the hinge gap has %d px of ink on it: the halves are not split",
          ink_count(gap));

    /* Through a whole turn, both halves carry something legible at every step. */
    for (i = 0u; i < 70u; i++)
    {
        run(1);
        if (app_page_flipclock_turning(&s_flip, 5u))
        {
            break;
        }
    }
    while (app_page_flipclock_turning(&s_flip, 5u))
    {
        if (ink_count(top) > 20)
        {
            seen_ink_top++;
        }
        if (ink_count(bot) > 20)
        {
            seen_ink_bot++;
        }
        run(1);
    }
    CHECK(seen_ink_top >= (int)(FLIP_STEPS - 2u), "the upper half went blank on %d of the frames",
          (int)(FLIP_STEPS - 2u) - seen_ink_top);
    CHECK(seen_ink_bot >= (int)(FLIP_STEPS - 2u), "the lower half went blank on %d of the frames",
          (int)(FLIP_STEPS - 2u) - seen_ink_bot);
}

/* -------------------------------------------------------------------------- */
/* F  Damage: one digit turning repaints one digit                             */
/* -------------------------------------------------------------------------- */

/**
 * The damage model is one rectangle, and this page reports it a cell at a time: with
 * a single digit turning, every pixel outside that digit's card and the two colons
 * (the colons blink) must be untouched.
 */
static void test_damage_is_local(void)
{
    static cgl_color_t before[CGL_CFG_SCREEN_W * CGL_CFG_SCREEN_H];
    uint8_t i;
    int16_t y;
    int16_t x;
    cgl_rect_t card = app_page_flipclock_cell_rect(5u);
    int outside_changed = 0;

    anchor_at(10u, 9u, 0u);

    /* Catch the second boundary, then wait until the turn is really under way (a
       frame or two in), and compare the whole screen across one more step. */
    for (i = 0u; i < 70u; i++)
    {
        run(1);
        if (app_page_flipclock_turn_step(&s_flip, 5u) >= 4u)
        {
            break;
        }
    }
    CHECK(app_page_flipclock_turn_step(&s_flip, 5u) >= 4u, "the turn never got under way");

    (void)memcpy(before, s_framebuffer, sizeof(before));
    run(1);

    for (y = 0; y < CGL_CFG_SCREEN_H; y++)
    {
        for (x = 0; x < CGL_CFG_SCREEN_W; x++)
        {
            cgl_color_t now = s_framebuffer[((uint32_t)y * CGL_CFG_SCREEN_W) + x];
            cgl_color_t was = before[((uint32_t)y * CGL_CFG_SCREEN_W) + x];
            bool in_card;
            bool in_colon = false;
            uint8_t c;

            if (now == was)
            {
                continue;
            }
            in_card = cgl_rect_contains_point(card, x, y);
            for (c = 0u; c < FLIP_COLONS; c++)
            {
                if (cgl_rect_contains_point(app_page_flipclock_colon_rect(c), x, y))
                {
                    in_colon = true;
                }
            }
            if (!in_card && !in_colon)
            {
                outside_changed++;
            }
        }
    }
    CHECK(outside_changed == 0,
          "a single turning digit repainted %d pixels outside its own card", outside_changed);
}

/* -------------------------------------------------------------------------- */
/* G  Leaving the page and coming back does not restart the clock              */
/* -------------------------------------------------------------------------- */

/**
 * The bug this test exists for: the navigator **destroys** the page it pops
 * (`nav__finish()` -> `nav__detach_destroy()`, cgl_page.c), so entering the flip clock
 * a second time runs `on_create()` a second time. An anchor taken there -- or on the
 * first frame after it -- restarts the reading at `FLIP_START_*` and silently throws
 * away every second the user spent on another page.
 *
 * `RESET` + `PUSH` is used rather than `BACK` because the flip clock is this test's
 * nav root; it tears the page down through exactly the same `nav__detach_destroy()`
 * path that a BACK out of this page uses in the application.
 */
static void test_reentry_keeps_time(void)
{
    static cgl_page_t away;
    static const cgl_page_vt_t away_vt = {
        .type = "away", .on_create = NULL, .on_destroy = NULL, .on_enter = NULL, .on_exit = NULL,
        .on_pause = NULL, .on_resume = NULL, .on_step = NULL, .on_frame = NULL, .on_event = NULL,
    };
    const int away_frames = 2 * (int)(CGL_CLOCK_MS_PER_S / CGL_CFG_CLOCK_STEP_MS);
    uint8_t want[FLIP_DIGITS];
    uint32_t sod_before;
    uint32_t sod;
    uint8_t i;

    anchor_at(10u, 9u, 0u);
    sod_before = app_page_flipclock_seconds_of_day(&s_flip);
    CHECK(sod_before == ((10u * 3600u) + (9u * 60u)), "the page is not anchored at 10:09:00");

    /* Leave the page: the navigator destroys it on the way out. */
    cgl_page_init(&away, &away_vt, "away", NULL);
    CHECK(cgl_page_nav_reset(&s_nav, &away), "the flip clock could not be left");
    run(away_frames);

    /* Come back: `on_create()` runs again, the reading must not. */
    CHECK(cgl_page_nav_push(&s_nav, &s_flip.base), "the flip clock could not be entered again");
    run(2);
    sod = app_page_flipclock_seconds_of_day(&s_flip);
    CHECK(sod == (sod_before + 2u),
          "the reading restarted: it is %02u:%02u:%02u after leaving and coming back, expected "
          "%02u:%02u:%02u",
          (unsigned)(sod / 3600u), (unsigned)((sod / 60u) % 60u), (unsigned)(sod % 60u),
          (unsigned)((sod_before + 2u) / 3600u), (unsigned)(((sod_before + 2u) / 60u) % 60u),
          (unsigned)((sod_before + 2u) % 60u));

    /* ... and the cards must show that reading, not the one the page booted at (the
       entrance flip has landed by now). */
    run((int)FLIP_STEPS + 2);
    sod = app_page_flipclock_seconds_of_day(&s_flip);
    expected_digits((uint8_t)(sod / 3600u), (uint8_t)((sod / 60u) % 60u), (uint8_t)(sod % 60u), want);
    for (i = 0u; i < (uint8_t)FLIP_DIGITS; i++)
    {
        CHECK(app_page_flipclock_digit_at(&s_flip, i) == want[i],
              "after re-entering, digit %u shows %u, its own clock says %u", (unsigned)i,
              (unsigned)app_page_flipclock_digit_at(&s_flip, i), (unsigned)want[i]);
    }
}

/* -------------------------------------------------------------------------- */

int main(void)
{
    if (cgl_display_init(&s_display, &s_mock_drv, NULL) != 0)
    {
        return 1;
    }
    cgl_page_nav_init(&s_nav, "flip",
                      cgl_rect(0, 0, (int16_t)(CGL_CFG_SCREEN_W - 1),
                               (int16_t)(CGL_CFG_SCREEN_H - 1)));

    s_links.smash = NULL;
    s_links.bullet = NULL;
    s_links.info = NULL;
    s_links.menu = NULL;
    s_links.clock = NULL;
    s_links.flip = &s_flip;
    s_ctx.screen = &s_screen;
    s_ctx.nav = &s_nav;
    s_ctx.app = &s_links;

    app_page_flipclock_attach(&s_flip.base, &s_ctx);
    if (cgl_screen_init(&s_screen, &s_display, &s_nav) != 0)
    {
        return 1;
    }
    app_page_flipclock_set_time(&s_flip, 10u, 9u, 0u);
    (void)cgl_page_nav_reset(&s_nav, &s_flip.base);
    cgl_screen_frame(&s_screen, 0u);

    printf("A  the turn: step -> progress -> angle -> cosine%s\n", HOUR_12_MODE ? " (12 hour build)" : "");
    test_turn_curve();
    printf("B  the layout, against the font it magnifies\n");
    test_layout();
    printf("C  the digits a reading maps to\n");
    test_digit_mapping();
    printf("D  the state machine over real frames\n");
    test_second_boundary();
    test_flip_all();
    test_covered_page();
    printf("E  both ends of the turn are the resting picture\n");
    test_endpoints_are_exact();
    test_card_is_drawn();
    printf("F  damage: one digit turning repaints one digit\n");
    test_damage_is_local();
    printf("G  leaving and coming back keeps the time\n");
    test_reentry_keeps_time();

    if (s_fails == 0)
    {
        printf("all passed.\n");
        return 0;
    }
    printf("%d failed.\n", s_fails);
    return 1;
}
