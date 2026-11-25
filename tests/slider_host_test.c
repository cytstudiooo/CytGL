// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    slider_host_test.c
  * @brief   Spec of the draggable slider (src/core/cgl_slider.c).
  *
  *  A slider is the first widget in the framework that runs the value <-> pixel
  *  mapping in **both** directions, and both directions are the things a picture
  *  cannot check:
  *
  *   1. **The round trip.** For a set of values: draw the handle, find where it
  *      landed, touch that pixel, and require the value that comes back to be the
  *      one that was drawn. That single test covers `cgl_math_frac_q8()`,
  *      `cgl_math_value_q8()`, the travel insets and the handle-thickness clamp
  *      at once, and it is the property the widget exists to have -- a handle
  *      that is not where the finger thinks it is, is a slider that "jumps".
  *   2. **The ends are exact**: the first and last pixel of the travel are
  *      `vmin` and `vmax`, and dragging past either end clamps rather than
  *      wrapping or overflowing.
  *   3. **`on_change` fires on the user and not on the caller.** `set_value()`
  *      must not call it (it is the page writing its own data model) and a drag
  *      and `nudge()` must.
  *   4. **The drawing stays inside the frame.** The groove and the handle are
  *      round-capped strokes, and a round cap extends by half the thickness --
  *      so "nothing is painted outside the frame" is exactly the assertion that
  *      catches a capsule whose ends were not pulled in.
  *   5. **Self-clearing**: `bg` covers the whole frame, including the rows above
  *      and below the groove that a naive implementation forgets.
  *   6. **Vertical, reversed, and disabled** are the same widget, not three
  *      special cases.
  *
  *  Build & run
  *  -----------
  *      cmake -B build/host -DCYTGL_BUILD_TESTS=ON
  *      cmake --build build/host
  *      ctest --test-dir build/host -R slider_test --output-on-failure
  ******************************************************************************
  */
#include <stdio.h>

#include <cytgl/cgl_slider.h>
#include <cytgl/cytgl_config.h>
#include "test_image_out.h"

#define FB_W CGL_CFG_SCREEN_W
#define FB_H CGL_CFG_SCREEN_H

#define PX(x, y) s_fb[((int32_t)(y) * (int32_t)FB_W) + (int32_t)(x)]

#define C_BG CGL_RGB565(16, 18, 24)
#define C_TRK CGL_RGB565(64, 70, 84)
#define C_FILL CGL_RGB565(255, 176, 32)
#define C_KNOB CGL_RGB565(238, 232, 213)
#define C_OUT CGL_RGB565(0, 255, 0) /* sentinel */

#define SL_X 20
#define SL_Y 40
#define SL_W 280
#define SL_H 20

static cgl_color_t s_fb[FB_W * FB_H];
static cgl_canvas_t s_canvas;
static cgl_slider_t s_sl;

static int s_fails = 0;
static int s_changes = 0;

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

static void on_change(cgl_slider_t *s, void *user)
{
    s_changes++;
    (void)s;
    (void)user;
}

static void scene_begin(void)
{
    int32_t i;

    for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
    {
        s_fb[i] = C_OUT;
    }
}

static void render(void)
{
    cgl_canvas_init(&s_canvas, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);
    cgl_widget_draw_tree(&s_sl.base, &s_canvas);
}

static cgl_rect_t frame(void)
{
    return cgl_rect_wh(SL_X, SL_Y, SL_W, SL_H);
}

/** A plain horizontal slider, range 0..100, value 0. */
static void slider_begin(void)
{
    cgl_slider_init(&s_sl, "s", frame(), C_BG, C_TRK, C_FILL, C_KNOB);
    cgl_slider_set_on_change(&s_sl, on_change, NULL);
    s_changes = 0;
    scene_begin();
}

static bool touch(uint8_t kind, int16_t x, int16_t y)
{
    cgl_event_t ev;

    ev.kind = kind;
    ev.key = 0u;
    ev.x = x;
    ev.y = y;
    ev.hold_ms = 0u;
    return cgl_widget_dispatch_event(&s_sl.base, &ev);
}

/** Average x of every pixel of the given colour (the handle's centre, in effect). */
static int16_t centre_x_of(cgl_color_t want)
{
    int32_t sum = 0;
    int16_t n = 0;
    int16_t x;
    int16_t y;

    for (y = 0; y < FB_H; y++)
    {
        for (x = 0; x < FB_W; x++)
        {
            if (PX(x, y) == want)
            {
                sum += x;
                n++;
            }
        }
    }
    return (n == 0) ? -1 : (int16_t)(sum / n);
}

static uint32_t outside_frame(cgl_rect_t f)
{
    uint32_t n = 0u;
    int16_t x;
    int16_t y;

    for (y = f.y0 - 3; y <= (int16_t)(f.y1 + 3); y++)
    {
        for (x = f.x0 - 3; x <= (int16_t)(f.x1 + 3); x++)
        {
            if ((x < 0) || (y < 0) || (x >= FB_W) || (y >= FB_H))
            {
                continue;
            }
            if ((x < f.x0) || (x > f.x1) || (y < f.y0) || (y > f.y1))
            {
                if (PX(x, y) != C_OUT)
                {
                    n++;
                }
            }
        }
    }
    return n;
}

/* -------------------------------------------------------------------------- */
/* 1. the ends of the travel are exact                                        */
/* -------------------------------------------------------------------------- */

static void test_ends(void)
{
    cgl_rect_t f = frame();

    slider_begin();
    /* The first pixel that can be touched on the travel: the handle's centre at
       vmin is inset by half the handle, which is exactly where the groove's cap
       is. Touching the frame's left edge must give vmin, not a negative value. */
    CHECK(touch(CGL_EV_TOUCH_DOWN, f.x0, SL_Y + 10), "a touch on the frame is consumed");
    CHECK(cgl_slider_get_value(&s_sl) == 0, "the left edge of the frame is vmin (got %ld)",
          (long)cgl_slider_get_value(&s_sl));
    (void)touch(CGL_EV_TOUCH_UP, f.x0, SL_Y + 10);

    CHECK(touch(CGL_EV_TOUCH_DOWN, f.x1, SL_Y + 10), "a touch on the right edge is consumed");
    CHECK(cgl_slider_get_value(&s_sl) == 100, "the right edge of the frame is vmax (got %ld)",
          (long)cgl_slider_get_value(&s_sl));

    /* Dragging past the end clamps instead of wrapping. */
    (void)touch(CGL_EV_TOUCH_MOVE, (int16_t)(f.x1 + 200), SL_Y + 10);
    CHECK(cgl_slider_get_value(&s_sl) == 100, "dragging past the end stays at vmax");
    (void)touch(CGL_EV_TOUCH_MOVE, (int16_t)(f.x0 - 200), SL_Y + 10);
    CHECK(cgl_slider_get_value(&s_sl) == 0, "and past the other end at vmin (got %ld)",
          (long)cgl_slider_get_value(&s_sl));
    (void)touch(CGL_EV_TOUCH_UP, f.x0, SL_Y + 10);

    /* The middle is the middle. */
    CHECK(touch(CGL_EV_TOUCH_DOWN, (int16_t)((f.x0 + f.x1) / 2), SL_Y + 10),
          "a touch in the middle is consumed");
    {
        int32_t v = cgl_slider_get_value(&s_sl);

        CHECK((v >= 48) && (v <= 52), "the middle of the frame is the middle of the range (got %ld)",
              (long)v);
    }
    (void)touch(CGL_EV_TOUCH_UP, (int16_t)((f.x0 + f.x1) / 2), SL_Y + 10);
}

/* -------------------------------------------------------------------------- */
/* 2. the round trip: drawn position -> touch -> the same value               */
/* -------------------------------------------------------------------------- */

static void test_round_trip(void)
{
    static const int32_t values[] = { 0, 1, 10, 25, 50, 75, 90, 99, 100 };
    uint8_t i;
    int16_t last_x = -1;

    for (i = 0u; i < (uint8_t)(sizeof(values) / sizeof(values[0])); i++)
    {
        int16_t kx;

        slider_begin();
        cgl_slider_set_value(&s_sl, values[i]);
        render();
        kx = centre_x_of(C_KNOB);
        CHECK(kx >= 0, "value %ld drew a handle", (long)values[i]);

        /* The handle's position must be monotone in the value -- the property a
           "jumping slider" would violate. */
        CHECK(kx > last_x, "the handle moves right as the value grows (%d after %d)", (int)kx,
              (int)last_x);
        last_x = kx;

        /* Touch the pixel the handle was drawn on, and require the value back. */
        (void)touch(CGL_EV_TOUCH_DOWN, kx, (int16_t)(SL_Y + (SL_H / 2)));
        {
            int32_t got = cgl_slider_get_value(&s_sl);
            int32_t d = got - values[i];

            if (d < 0)
            {
                d = -d;
            }
            CHECK(d <= 1, "value %ld was drawn at x=%d and that pixel reads back as %ld",
                  (long)values[i], (int)kx, (long)got);
        }
        (void)touch(CGL_EV_TOUCH_UP, kx, (int16_t)(SL_Y + (SL_H / 2)));
    }
}

/* -------------------------------------------------------------------------- */
/* 3. who moves the value                                                     */
/* -------------------------------------------------------------------------- */

static void test_callbacks(void)
{
    slider_begin();

    cgl_slider_set_value(&s_sl, 40);
    CHECK(s_changes == 0, "set_value() is the caller's own write: no on_change (got %d)", s_changes);

    cgl_slider_set_value(&s_sl, 40);
    CHECK(s_changes == 0, "and re-setting it is not an event either");

    CHECK(cgl_slider_nudge(&s_sl, 10), "a nudge that moves the value says so");
    CHECK(cgl_slider_get_value(&s_sl) == 50, "and it moved by exactly that (got %ld)",
          (long)cgl_slider_get_value(&s_sl));
    CHECK(s_changes == 1, "a nudge is the user: it fires on_change (got %d)", s_changes);

    CHECK(cgl_slider_nudge(&s_sl, -5), "a negative nudge works");
    CHECK(cgl_slider_get_value(&s_sl) == 45, "and lands where it should");

    /* At the limit a nudge is a no-op and must not fire anything. */
    cgl_slider_set_value(&s_sl, 100);
    s_changes = 0;
    CHECK(!cgl_slider_nudge(&s_sl, 1), "a nudge past vmax does nothing");
    CHECK(s_changes == 0, "and fires nothing");

    /* A drag fires it once per value change, not once per event. */
    s_changes = 0;
    (void)touch(CGL_EV_TOUCH_DOWN, SL_X + 1, SL_Y + 10);
    (void)touch(CGL_EV_TOUCH_MOVE, SL_X + 60, SL_Y + 10);
    (void)touch(CGL_EV_TOUCH_MOVE, SL_X + 60, SL_Y + 10);
    (void)touch(CGL_EV_TOUCH_UP, SL_X + 60, SL_Y + 10);
    CHECK(s_changes == 2, "one change for the jump, one for the move (got %d)", s_changes);
    CHECK(!cgl_slider_is_grabbed(&s_sl), "the release lets go");
}

/* -------------------------------------------------------------------------- */
/* 4. it stays inside its frame, and it clears it                             */
/* -------------------------------------------------------------------------- */

static void test_drawing(void)
{
    cgl_rect_t f = frame();
    int16_t x;
    int16_t y;

    slider_begin();
    cgl_slider_set_value(&s_sl, 50);
    render();

    /* Self-clearing: every pixel of the frame is painted, including the rows
       above and below the groove. */
    {
        uint32_t left = 0u;

        for (y = f.y0; y <= f.y1; y++)
        {
            for (x = f.x0; x <= f.x1; x++)
            {
                if (PX(x, y) == C_OUT)
                {
                    left++;
                }
            }
        }
        CHECK(left == 0u, "the whole frame is cleared (%lu pixels left)", (unsigned long)left);
    }

    /* Nothing outside it -- the assertion that catches a round cap that was not
       pulled in by half its thickness. */
    CHECK(outside_frame(f) == 0u, "nothing is painted outside the frame (%lu pixels)",
          (unsigned long)outside_frame(f));

    /* The groove is thinner than the widget, so the frame's top and bottom rows
       are the background and not the track colour. */
    CHECK(PX(f.x0 + 5, f.y0) == C_BG, "above the groove is the background");
    CHECK(PX(f.x1 - 5, f.y1) == C_BG, "below the groove is the background");
}

/* -------------------------------------------------------------------------- */
/* 5. vertical, reversed, disabled                                            */
/* -------------------------------------------------------------------------- */

static void test_variants(void)
{
    cgl_rect_t f;

    /* Vertical: the low end is at the bottom (the bar's convention). */
    cgl_slider_init(&s_sl, "v", cgl_rect_wh(40, 20, 24, 120), C_BG, C_TRK, C_FILL, C_KNOB);
    cgl_slider_set_orient(&s_sl, CGL_BAR_VERTICAL);
    f = cgl_rect_wh(40, 20, 24, 120);
    CHECK(touch(CGL_EV_TOUCH_DOWN, f.x0 + 12, f.y1), "a touch at the bottom is consumed");
    CHECK(cgl_slider_get_value(&s_sl) == 0, "the bottom of a vertical slider is vmin (got %ld)",
          (long)cgl_slider_get_value(&s_sl));
    (void)touch(CGL_EV_TOUCH_MOVE, f.x0 + 12, f.y0);
    CHECK(cgl_slider_get_value(&s_sl) == 100, "and the top is vmax (got %ld)",
          (long)cgl_slider_get_value(&s_sl));
    (void)touch(CGL_EV_TOUCH_UP, f.x0 + 12, f.y0);

    /* Reversed: the low end moves to the far edge, and the two doors must agree
       about it (a reversed slider whose touch path forgot the flag would be a
       slider that jumps to the mirror image of where you touched). */
    slider_begin();
    cgl_slider_set_reverse(&s_sl, true);
    f = frame();
    (void)touch(CGL_EV_TOUCH_DOWN, f.x0, SL_Y + 10);
    CHECK(cgl_slider_get_value(&s_sl) == 100, "reversed: the left edge is vmax (got %ld)",
          (long)cgl_slider_get_value(&s_sl));
    (void)touch(CGL_EV_TOUCH_UP, f.x0, SL_Y + 10);
    cgl_slider_set_value(&s_sl, 100);
    render();
    /* Drawn, the handle of the maximum sits at the *left* edge. */
    CHECK(centre_x_of(C_KNOB) < (int16_t)((f.x0 + f.x1) / 2),
          "reversed: the maximum is drawn on the left");

    /* Disabled: no input, and a visibly different (dimmed) draw. */
    slider_begin();
    cgl_slider_set_value(&s_sl, 50);
    render();
    {
        cgl_color_t tracked = PX(SL_X + 5, SL_Y + 10);

        cgl_slider_set_enabled(&s_sl, false);
        CHECK(!cgl_slider_is_enabled(&s_sl), "is_enabled follows the setter");
        CHECK(!touch(CGL_EV_TOUCH_DOWN, SL_X + 60, SL_Y + 10), "a disabled slider takes no touch");
        CHECK(cgl_slider_get_value(&s_sl) == 50, "and does not move");
        render();
        CHECK(PX(SL_X + 5, SL_Y + 10) != tracked, "a disabled slider is drawn dimmed");
        CHECK(PX(SL_X + 5, SL_Y + 10) != C_OUT, "but it is still drawn (not invisible)");
    }
}

/* -------------------------------------------------------------------------- */
/* 6. ranges and percentages                                                  */
/* -------------------------------------------------------------------------- */

static void test_range(void)
{
    uint32_t before = cgl_slider_range_rejected();

    slider_begin();
    CHECK(cgl_slider_set_range(&s_sl, -20, 60), "a signed range is accepted");
    CHECK(cgl_slider_set_range(&s_sl, 0, 4095), "a wide range is accepted");
    cgl_slider_set_value(&s_sl, 4095);
    CHECK(cgl_slider_get_value(&s_sl) == 4095, "the top of a wide range is exact");
    CHECK(cgl_slider_get_percent(&s_sl) == 100u, "and it is 100 %% (got %u)",
          (unsigned)cgl_slider_get_percent(&s_sl));

    /* An inverted range is refused, counted, and changes nothing. */
    CHECK(!cgl_slider_set_range(&s_sl, 10, 5), "an inverted range is refused");
    CHECK(cgl_slider_range_rejected() == (before + 1u), "and it is counted (got %lu)",
          (unsigned long)cgl_slider_range_rejected());
    CHECK(cgl_slider_get_value(&s_sl) == 4095, "and the old range is still in place");

    /* Percentages round trip on the default range. */
    slider_begin();
    cgl_slider_set_percent(&s_sl, 50u);
    CHECK(cgl_slider_get_value(&s_sl) == 50, "50 %% of 0..100 is 50 (got %ld)",
          (long)cgl_slider_get_value(&s_sl));
    cgl_slider_set_percent(&s_sl, 200u);
    CHECK(cgl_slider_get_value(&s_sl) == 100, "a percentage above 100 clamps");
}

/* -------------------------------------------------------------------------- */
/* 7. the picture                                                             */
/* -------------------------------------------------------------------------- */

static void test_gallery(void)
{
    static cgl_slider_t a;
    static cgl_slider_t b;
    static cgl_slider_t c;
    static cgl_widget_t root;
    int32_t i;

    cgl_slider_init(&a, "a", cgl_rect_wh(10, 20, 300, 26), C_BG, C_TRK, C_FILL, C_KNOB);
    cgl_slider_init(&b, "b", cgl_rect_wh(10, 60, 300, 26), C_BG, C_TRK, C_FILL, C_KNOB);
    cgl_slider_init(&c, "c", cgl_rect_wh(10, 100, 300, 26), C_BG, C_TRK, C_FILL, C_KNOB);
    cgl_slider_set_value(&a, 30);
    cgl_slider_set_value(&b, 65);
    cgl_slider_set_geometry(&c, 6, 12, 0);
    cgl_slider_set_value(&c, 85);
    cgl_slider_set_reverse(&c, true);

    cgl_widget_init(&root, NULL, "root", cgl_rect_wh(0, 0, FB_W, FB_H));
    (void)cgl_widget_add_child(&root, &a.base);
    (void)cgl_widget_add_child(&root, &b.base);
    (void)cgl_widget_add_child(&root, &c.base);

    for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
    {
        s_fb[i] = CGL_CFG_BG_COLOR;
    }
    cgl_canvas_init(&s_canvas, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);
    cgl_widget_draw_tree(&root, &s_canvas);

    img_dump_ppm("build/slider_test.ppm", 0, s_fb, FB_W, FB_H);
    img_dump_bmp("build/slider_test.bmp", 0, s_fb, FB_W, FB_H);
}

/* -------------------------------------------------------------------------- */

int main(void)
{
    printf("slider_test\n");

    test_ends();
    test_round_trip();
    test_callbacks();
    test_drawing();
    test_variants();
    test_range();
    test_gallery();

    if (s_fails != 0)
    {
        printf("slider_test: %d FAILURE(S)\n", s_fails);
        return 1;
    }
    printf("slider_test: ok (wrote build/slider_test.ppm / .bmp)\n");
    return 0;
}
