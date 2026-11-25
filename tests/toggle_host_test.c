// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    toggle_host_test.c
  * @brief   Spec of the animated on/off switch (src/core/cgl_toggle.c).
  *
  *  A toggle is a button with a memory plus a tween, so the things worth
  *  measuring are exactly the two halves of that sentence:
  *
  *   1. **The state flips at once and the pixels follow.** `cgl_toggle_is_on()`
  *      answers before the animation has moved a pixel -- a page that reads it
  *      in `on_change` must get the new answer, not the old one.
  *   2. **One tween drives both the knob and the track**, so they cannot
  *      disagree: at any point during the flip the knob's position and the
  *      track's colour are both the same fraction of the way across.
  *   3. **A snap and the end of an animation are the same pixels.** That is the
  *      property that makes "restore the saved setting without animating" look
  *      identical to "the user flipped it and it finished".
  *   4. **The release is what acts, and only inside.** Sliding off cancels, the
  *      same rule the button follows.
  *   5. **Keys need focus** -- the framework has no focus manager (cgl_button.h),
  *      so an unfocused toggle must fall through rather than swallow the key.
  *   6. **Self-clearing**, including the four corners outside the capsule, which
  *      is where a capsule-shaped widget leaves its frame unpainted.
  *
  *  Build & run
  *  -----------
  *      cmake -B build/host -DCYTGL_BUILD_TESTS=ON
  *      cmake --build build/host
  *      ctest --test-dir build/host -R toggle_test --output-on-failure
  ******************************************************************************
  */
#include <stdio.h>

#include <cytgl/cgl_toggle.h>
#include <cytgl/cytgl_config.h>
#include "test_image_out.h"

#define FB_W CGL_CFG_SCREEN_W
#define FB_H CGL_CFG_SCREEN_H

#define PX(x, y) s_fb[((int32_t)(y) * (int32_t)FB_W) + (int32_t)(x)]

#define C_BG CGL_RGB565(16, 18, 24)
#define C_OFF CGL_RGB565(56, 64, 88)
#define C_ON CGL_RGB565(255, 176, 32)
#define C_KNOB CGL_RGB565(238, 232, 213)
#define C_OUT CGL_RGB565(0, 255, 0) /* sentinel */

#define TG_X 40
#define TG_Y 40
#define TG_W 60
#define TG_H 30

static cgl_color_t s_fb[FB_W * FB_H];
static cgl_canvas_t s_canvas;
static cgl_toggle_t s_tg;

static int s_fails = 0;
static int s_flips = 0;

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

static void on_change(cgl_toggle_t *t, void *user)
{
    s_flips++;
    (void)t;
    (void)user;
}

static cgl_rect_t frame(void)
{
    return cgl_rect_wh(TG_X, TG_Y, TG_W, TG_H);
}

static void toggle_begin(void)
{
    cgl_toggle_init(&s_tg, "t", frame(), C_BG, C_OFF, C_ON, C_KNOB);
    cgl_toggle_set_on_change(&s_tg, on_change, NULL);
    s_flips = 0;
}

static void render(void)
{
    cgl_canvas_init(&s_canvas, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);
    cgl_widget_draw_tree(&s_tg.base, &s_canvas);
}

static void scene_render(void)
{
    int32_t i;

    for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
    {
        s_fb[i] = C_OUT;
    }
    render();
}

static bool touch(uint8_t kind, int16_t x, int16_t y)
{
    cgl_event_t ev;

    ev.kind = kind;
    ev.key = 0u;
    ev.x = x;
    ev.y = y;
    ev.hold_ms = 0u;
    return cgl_widget_dispatch_event(&s_tg.base, &ev);
}

static bool key(uint8_t kind)
{
    cgl_event_t ev;

    ev.kind = kind;
    ev.key = 0u;
    ev.x = 0;
    ev.y = 0;
    ev.hold_ms = 0u;
    return cgl_widget_dispatch_event(&s_tg.base, &ev);
}

/** Average x of every pixel of `want` -- the knob's centre, in effect. */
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

/* -------------------------------------------------------------------------- */
/* 1. state, snap, and "same pixels"                                          */
/* -------------------------------------------------------------------------- */

static void test_state(void)
{
    toggle_begin();
    CHECK(!cgl_toggle_is_on(&s_tg), "a fresh toggle is off");
    CHECK(cgl_toggle_shown_q8(&s_tg) == 0u, "and drawn fully off");
    CHECK(!cgl_toggle_is_animating(&s_tg), "with nothing animating");

    scene_render();
    {
        int16_t off_x = centre_x_of(C_KNOB);

        CHECK(off_x >= 0, "the knob is drawn when off");

        cgl_toggle_set_on(&s_tg, true, false);
        CHECK(cgl_toggle_is_on(&s_tg), "set_on(true) flips the state at once");
        CHECK(s_flips == 1, "and fires on_change once (got %d)", s_flips);
        CHECK(cgl_toggle_shown_q8(&s_tg) == 256u, "a snap is drawn fully on (got %u)",
              (unsigned)cgl_toggle_shown_q8(&s_tg));
        CHECK(!cgl_toggle_is_animating(&s_tg), "a snap leaves nothing running");

        scene_render();
        CHECK(centre_x_of(C_KNOB) > off_x, "the knob moved right (%d after %d)",
              (int)centre_x_of(C_KNOB), (int)off_x);
    }

    /* Re-setting the state it already has is not an event. */
    s_flips = 0;
    cgl_toggle_set_on(&s_tg, true, false);
    CHECK(s_flips == 0, "setting the state it already has fires nothing (got %d)", s_flips);

    /* A snap and the end of an animation must be the same pixels: the knob's
       resting place may not depend on how it got there. */
    {
        int16_t snapped = centre_x_of(C_KNOB);

        cgl_toggle_set_on(&s_tg, false, false);
        cgl_toggle_set_on(&s_tg, true, true);
        CHECK(cgl_toggle_is_animating(&s_tg), "an animated flip starts a tween");
        cgl_widget_update_tree(&s_tg.base, CGL_CFG_TOGGLE_MS);
        CHECK(!cgl_toggle_is_animating(&s_tg), "and finishes after its duration");
        CHECK(cgl_toggle_shown_q8(&s_tg) == 256u, "at exactly the on position (got %u)",
              (unsigned)cgl_toggle_shown_q8(&s_tg));
        scene_render();
        CHECK(centre_x_of(C_KNOB) == snapped, "the animated end is the snapped position (%d vs %d)",
              (int)centre_x_of(C_KNOB), (int)snapped);
    }
}

/* -------------------------------------------------------------------------- */
/* 2. one tween, two interpolations                                           */
/* -------------------------------------------------------------------------- */

static void test_midway(void)
{
    uint16_t half;
    int16_t off_x;
    int16_t on_x;
    cgl_color_t off_track;
    cgl_color_t on_track;

    toggle_begin();
    scene_render();
    off_x = centre_x_of(C_KNOB);
    off_track = PX(TG_X + TG_W - 4, TG_Y + 6); /* inside the capsule, away from the knob */

    cgl_toggle_set_on(&s_tg, true, false);
    scene_render();
    on_x = centre_x_of(C_KNOB);
    on_track = PX(TG_X + TG_W - 4, TG_Y + 6);

    CHECK(off_track != on_track, "the track colour really is different in the two states");

    /* Half way through the flip both the position and the colour have to be
       between the two ends -- and neither may be at either end yet. */
    toggle_begin();
    cgl_toggle_set_on(&s_tg, true, true);
    cgl_widget_update_tree(&s_tg.base, (uint32_t)(CGL_CFG_TOGGLE_MS / 4u));
    half = cgl_toggle_shown_q8(&s_tg);
    CHECK((half > 0u) && (half < 256u), "a quarter of the way in, the flip is part way (got %u)",
          (unsigned)half);
    scene_render();
    {
        int16_t mid_x = centre_x_of(C_KNOB);

        CHECK((mid_x > off_x) && (mid_x < on_x), "the knob is between the two ends (%d in (%d,%d))",
              (int)mid_x, (int)off_x, (int)on_x);
    }
    {
        cgl_color_t mid = PX(TG_X + TG_W - 4, TG_Y + 6);

        CHECK(mid != off_track, "the track colour has left the off colour");
        CHECK(mid != on_track, "and has not reached the on colour");
    }

    /* Finishing it does not overshoot. */
    cgl_widget_update_tree(&s_tg.base, CGL_CFG_TOGGLE_MS);
    CHECK(cgl_toggle_shown_q8(&s_tg) == 256u, "the flip ends exactly on (got %u)",
          (unsigned)cgl_toggle_shown_q8(&s_tg));
    scene_render();
    CHECK(centre_x_of(C_KNOB) == on_x, "and the knob ends exactly at the on position");
}

/* -------------------------------------------------------------------------- */
/* 3. the flip is on release, and only inside                                 */
/* -------------------------------------------------------------------------- */

static void test_touch(void)
{
    toggle_begin();

    /* Press and release inside: one flip. */
    CHECK(touch(CGL_EV_TOUCH_DOWN, TG_X + 10, TG_Y + 15), "a press inside is consumed");
    CHECK(!cgl_toggle_is_on(&s_tg), "the flip does not happen on the press");
    CHECK(touch(CGL_EV_TOUCH_UP, TG_X + 10, TG_Y + 15), "the release inside is consumed");
    CHECK(cgl_toggle_is_on(&s_tg), "and it flips (the animation is the feedback)");
    CHECK(s_flips == 1, "one flip, one callback (got %d)", s_flips);
    cgl_widget_update_tree(&s_tg.base, CGL_CFG_TOGGLE_MS);

    /* Press inside, slide off, release outside: no flip. */
    CHECK(touch(CGL_EV_TOUCH_DOWN, TG_X + 10, TG_Y + 15), "a second press is consumed");
    CHECK(touch(CGL_EV_TOUCH_UP, TG_X + 200, TG_Y + 15), "releasing outside is still ours");
    CHECK(cgl_toggle_is_on(&s_tg), "sliding off cancels: the state did not change");
    CHECK(s_flips == 1, "and nothing was reported (got %d)", s_flips);

    /* A touch that never touched it is not ours. */
    CHECK(!touch(CGL_EV_TOUCH_DOWN, TG_X + 200, TG_Y + 15), "a press outside is not consumed");
    CHECK(!touch(CGL_EV_TOUCH_UP, TG_X + 200, TG_Y + 15), "and its release is not either");
    CHECK(cgl_toggle_is_on(&s_tg), "and the state did not change");
}

/* -------------------------------------------------------------------------- */
/* 4. keys need focus                                                         */
/* -------------------------------------------------------------------------- */

static void test_keys(void)
{
    toggle_begin();

    CHECK(!key(CGL_EV_KEY_UP), "an unfocused toggle does not take the keys");
    CHECK(!cgl_toggle_is_on(&s_tg), "and does not flip");

    cgl_toggle_set_focused(&s_tg, true);
    CHECK(cgl_toggle_is_focused(&s_tg), "is_focused follows the setter");
    CHECK(key(CGL_EV_KEY_UP), "a focused toggle takes KEY_UP");
    CHECK(cgl_toggle_is_on(&s_tg), "and flips");
    CHECK(s_flips == 1, "reporting it once (got %d)", s_flips);

    /* KEY_DOWN is deliberately not consumed: the toggle has no pressed look, so
       swallowing it would only rob some other widget. */
    CHECK(!key(CGL_EV_KEY_DOWN), "KEY_DOWN falls through");
    CHECK(!key(CGL_EV_KEY_LONG), "a long key press falls through too");
}

/* -------------------------------------------------------------------------- */
/* 5. self-clearing and the disabled look                                     */
/* -------------------------------------------------------------------------- */

static void test_drawing(void)
{
    cgl_rect_t f = frame();
    int16_t x;
    int16_t y;
    uint32_t left = 0u;

    toggle_begin();
    scene_render();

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
    CHECK(left == 0u, "the whole frame is cleared, corners included (%lu left)",
          (unsigned long)left);
    /* The corners really are outside the capsule, and really are the background
       colour -- that is what makes `bg` mean "what is behind the switch". */
    CHECK(PX(f.x0, f.y0) == C_BG, "the corner is painted with bg (0x%04X)",
          (unsigned)PX(f.x0, f.y0));
    CHECK(PX((int16_t)(f.x0 + 30), (int16_t)(f.y0 + 15)) != C_BG, "the middle is the track");

    /* Disabled: dimmed, and inert. */
    toggle_begin();
    cgl_toggle_set_on(&s_tg, true, false);
    scene_render();
    {
        cgl_color_t on_track = PX((int16_t)(f.x0 + 6), (int16_t)(f.y0 + 15));

        cgl_toggle_set_enabled(&s_tg, false);
        CHECK(!cgl_toggle_is_enabled(&s_tg), "is_enabled follows the setter");
        CHECK(!touch(CGL_EV_TOUCH_DOWN, f.x0 + 10, f.y0 + 15), "a disabled toggle takes no touch");
        CHECK(!key(CGL_EV_KEY_UP), "and no keys");
        scene_render();
        CHECK(PX((int16_t)(f.x0 + 6), (int16_t)(f.y0 + 15)) != on_track,
              "a disabled toggle is drawn dimmed");
        CHECK(PX((int16_t)(f.x0 + 6), (int16_t)(f.y0 + 15)) != C_OUT,
              "but it is still drawn");
    }
}

/* -------------------------------------------------------------------------- */
/* 6. the picture                                                             */
/* -------------------------------------------------------------------------- */

static void test_gallery(void)
{
    static cgl_toggle_t a;
    static cgl_toggle_t b;
    static cgl_toggle_t c;
    static cgl_widget_t root;
    int32_t i;

    cgl_toggle_init(&a, "off", cgl_rect_wh(20, 30, 70, 32), C_BG, C_OFF, C_ON, C_KNOB);
    cgl_toggle_init(&b, "on", cgl_rect_wh(120, 30, 70, 32), C_BG, C_OFF, C_ON, C_KNOB);
    cgl_toggle_set_on(&b, true, false);
    cgl_toggle_init(&c, "mid", cgl_rect_wh(220, 30, 70, 32), C_BG, C_OFF, C_ON, C_KNOB);
    cgl_toggle_set_on(&c, true, true);
    cgl_widget_update_tree(&c.base, (uint32_t)(CGL_CFG_TOGGLE_MS / 3u));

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

    img_dump_ppm("build/toggle_test.ppm", 0, s_fb, FB_W, FB_H);
    img_dump_bmp("build/toggle_test.bmp", 0, s_fb, FB_W, FB_H);
}

/* -------------------------------------------------------------------------- */

int main(void)
{
    printf("toggle_test\n");

    test_state();
    test_midway();
    test_touch();
    test_keys();
    test_drawing();
    test_gallery();

    if (s_fails != 0)
    {
        printf("toggle_test: %d FAILURE(S)\n", s_fails);
        return 1;
    }
    printf("toggle_test: ok (wrote build/toggle_test.ppm / .bmp)\n");
    return 0;
}
