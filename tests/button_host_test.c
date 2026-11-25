// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    button_host_test.c
  * @brief   Spec of the push button widget (src/core/cgl_button.c).
  *
  *  The button is the first built-in widget that **takes input**, and input is
  *  the thing a screenshot can never settle: "the button looks pressed" says
  *  nothing about whether a click fired, whether sliding off cancelled it, or
  *  whether the same event was consumed twice. So what is measured here is the
  *  behaviour, not the picture:
  *
  *   1. **Self-clearing.** The framework never paints a background for a
  *      widget, so a button has to cover its whole frame -- including the four
  *      corners when it is rounded, which is the case a rounded rectangle gets
  *      wrong by construction.
  *   2. **Press and release are states, not frames.** Pressed changes the fill
  *      and stays changed until the matching release.
  *   3. **A click fires on release while pressed**, so sliding off the button
  *      and letting go outside cancels it -- the single most common bug in a
  *      hand-rolled touch handler.
  *   4. **Keys only reach a focused button.** The framework has no focus
  *      manager (see cgl_button.h), so this is the contract a page relies on
  *      when it moves its cursor: an unfocused button must return false and let
  *      the walk continue.
  *   5. **Disabled ignores everything** and clears a press that was in flight.
  *   6. **A setter damages only when the pixels can really change** -- a button
  *      whose caption is rewritten every frame must not repaint forever.
  *
  *  The last step renders a small panel of buttons (square, rounded, gradient,
  *  pressed, disabled) into build/button_test.ppm/.bmp.
  *
  *  Build & run
  *  -----------
  *      cmake -B build/host -DCYTGL_BUILD_TESTS=ON
  *      cmake --build build/host
  *      ctest --test-dir build/host -R button_test --output-on-failure
  ******************************************************************************
  */
#include <stdio.h>

#include <cytgl/cgl_button.h>
#include <cytgl/cgl_gradient.h>
#include <cytgl/cgl_layout.h>
#include <cytgl/cytgl_config.h>
#include "test_image_out.h"

#define FB_W CGL_CFG_SCREEN_W
#define FB_H CGL_CFG_SCREEN_H

#define PX(x, y) s_fb[((int32_t)(y) * (int32_t)FB_W) + (int32_t)(x)]

#define C_BG CGL_RGB565(56, 64, 88)
#define C_PR CGL_RGB565(120, 132, 176)
#define C_FG CGL_RGB565(238, 232, 213)
#define C_BD CGL_RGB565(255, 176, 32)
#define C_OUT CGL_RGB565(0, 255, 0) /* sentinel: "nothing was drawn here" */

static cgl_color_t s_fb[FB_W * FB_H];
static cgl_canvas_t s_canvas;

static int s_fails = 0;
static int s_cb_calls = 0;
static cgl_button_t *s_cb_last = NULL;
static uint32_t s_damage_calls = 0u;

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

static void render(cgl_widget_t *w)
{
    cgl_canvas_init(&s_canvas, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);
    cgl_widget_draw_tree(w, &s_canvas);
}

static void on_click(cgl_button_t *b, void *user)
{
    s_cb_calls++;
    s_cb_last = b;
    (void)user;
}

static void damage_sink(cgl_rect_t r, void *user)
{
    (void)r;
    (void)user;
    s_damage_calls++;
}

static void ev_touch(cgl_event_t *ev, uint8_t kind, int16_t x, int16_t y)
{
    ev->kind = kind;
    ev->key = 0u;
    ev->x = x;
    ev->y = y;
    ev->hold_ms = 0u;
}

static void ev_key(cgl_event_t *ev, uint8_t kind)
{
    ev->kind = kind;
    ev->key = 0u;
    ev->x = 0;
    ev->y = 0;
    ev->hold_ms = 0u;
}

/** How many pixels of `r` still hold the sentinel. */
static uint32_t unpainted(cgl_rect_t r)
{
    uint32_t n = 0u;
    int16_t x;
    int16_t y;

    for (y = r.y0; y <= r.y1; y++)
    {
        for (x = r.x0; x <= r.x1; x++)
        {
            if (PX(x, y) == C_OUT)
            {
                n++;
            }
        }
    }
    return n;
}

/* -------------------------------------------------------------------------- */
/* 1. self-clearing, including the rounded corners                            */
/* -------------------------------------------------------------------------- */

static void test_clears_its_frame(void)
{
    static cgl_button_t b;
    cgl_rect_t f = cgl_rect_wh(20, 20, 90, 30);

    /* Square: the trivial case. */
    cgl_button_init(&b, "sq", f, NULL, NULL, C_BG, C_PR, C_FG);
    scene_begin();
    render(&b.base);
    CHECK(unpainted(f) == 0u, "a square button must paint every pixel of its frame (%lu left)",
          (unsigned long)unpainted(f));

    /* Rounded: the four corners are outside the silhouette, so they are exactly
       the pixels a rounded rectangle leaves behind. They must be `corner`. */
    cgl_button_init(&b, "rd", f, NULL, NULL, C_BG, C_PR, C_FG);
    cgl_button_set_radius(&b, 6, CGL_RGB565(16, 18, 24));
    scene_begin();
    render(&b.base);
    CHECK(unpainted(f) == 0u, "a rounded button must paint every pixel of its frame too (%lu left)",
          (unsigned long)unpainted(f));
    CHECK(PX(f.x0, f.y0) == CGL_RGB565(16, 18, 24),
          "the corner area is painted with the corner colour (0x%04X)", (unsigned)PX(f.x0, f.y0));
    /* And the middle of the top edge is the fill, not the corner colour. */
    CHECK(PX(f.x0 + 45, f.y0 + 14) == C_BG, "the middle of the button is the fill");
}

/* -------------------------------------------------------------------------- */
/* 2. press / release state                                                   */
/* -------------------------------------------------------------------------- */

static void test_press_state(void)
{
    static cgl_button_t b;
    cgl_rect_t f = cgl_rect_wh(20, 20, 90, 30);

    cgl_button_init(&b, "p", f, NULL, NULL, C_BG, C_PR, C_FG);

    scene_begin();
    render(&b.base);
    CHECK(PX(f.x0 + 45, f.y0 + 15) == C_BG, "released shows bg (0x%04X)",
          (unsigned)PX(f.x0 + 45, f.y0 + 15));

    cgl_button_set_pressed(&b, true);
    CHECK(cgl_button_is_pressed(&b), "is_pressed follows set_pressed");
    scene_begin();
    render(&b.base);
    CHECK(PX(f.x0 + 45, f.y0 + 15) == C_PR, "pressed shows bg_press (0x%04X)",
          (unsigned)PX(f.x0 + 45, f.y0 + 15));

    cgl_button_set_pressed(&b, false);
    scene_begin();
    render(&b.base);
    CHECK(PX(f.x0 + 45, f.y0 + 15) == C_BG, "releasing goes back to bg");

    /* "Pass the same colour twice" must still give a visible pressed state. */
    {
        static cgl_button_t b2;

        cgl_button_init(&b2, "p2", cgl_rect_wh(0, 0, 40, 20), NULL, NULL, C_BG, C_BG, C_FG);
        CHECK(b2.bg_press != b2.bg, "a press that does not change the fill is not a press");
    }
}

/* -------------------------------------------------------------------------- */
/* 3. touch: click on release, cancel on slide-off                            */
/* -------------------------------------------------------------------------- */

static void test_touch(void)
{
    static cgl_button_t b;
    cgl_rect_t f = cgl_rect_wh(20, 20, 90, 30);
    cgl_event_t ev;
    uint32_t clicks0 = cgl_button_clicks();

    cgl_button_init(&b, "t", f, "OK", NULL, C_BG, C_PR, C_FG);
    cgl_button_set_on_click(&b, on_click, NULL);
    s_cb_calls = 0;

    /* Press inside, release inside: one click. */
    ev_touch(&ev, CGL_EV_TOUCH_DOWN, f.x0 + 10, f.y0 + 10);
    CHECK(cgl_widget_dispatch_event(&b.base, &ev), "TOUCH_DOWN inside must be consumed");
    CHECK(cgl_button_is_pressed(&b), "TOUCH_DOWN inside presses the button");
    CHECK(s_cb_calls == 0, "pressing must not fire the callback");

    ev_touch(&ev, CGL_EV_TOUCH_UP, f.x0 + 10, f.y0 + 10);
    CHECK(cgl_widget_dispatch_event(&b.base, &ev), "TOUCH_UP while pressed must be consumed");
    CHECK(s_cb_calls == 1, "one press/release is one click (got %d)", s_cb_calls);
    CHECK(s_cb_last == &b, "the callback gets its own button");
    CHECK(!cgl_button_is_pressed(&b), "the release clears the press");
    CHECK(cgl_button_clicks() == (clicks0 + 1u), "the click is counted (got %lu, want %lu)",
          (unsigned long)cgl_button_clicks(), (unsigned long)(clicks0 + 1u));

    /* Press inside, slide off, release outside: no click. */
    s_cb_calls = 0;
    ev_touch(&ev, CGL_EV_TOUCH_DOWN, f.x0 + 10, f.y0 + 10);
    (void)cgl_widget_dispatch_event(&b.base, &ev);
    ev_touch(&ev, CGL_EV_TOUCH_MOVE, f.x1 + 10, f.y0 + 10);
    CHECK(cgl_widget_dispatch_event(&b.base, &ev), "a MOVE that belongs to a pressed button is consumed");
    CHECK(!cgl_button_is_pressed(&b), "sliding off cancels the press");
    ev_touch(&ev, CGL_EV_TOUCH_UP, f.x1 + 10, f.y0 + 10);
    CHECK(!cgl_widget_dispatch_event(&b.base, &ev), "a release that is not ours must NOT be consumed");
    CHECK(s_cb_calls == 0, "sliding off then releasing must not click (got %d)", s_cb_calls);

    /* A touch that never touched this button is not ours at all. */
    ev_touch(&ev, CGL_EV_TOUCH_DOWN, f.x1 + 10, f.y0 + 10);
    CHECK(!cgl_widget_dispatch_event(&b.base, &ev), "TOUCH_DOWN outside must NOT be consumed");
    CHECK(!cgl_button_is_pressed(&b), "a touch outside does not press");

    /* The subtree offset moves the hit area with the widget. */
    cgl_widget_set_offset(&b.base, 50, 0);
    ev_touch(&ev, CGL_EV_TOUCH_DOWN, f.x0 + 60, f.y0 + 10);
    CHECK(cgl_widget_dispatch_event(&b.base, &ev), "the hit test must follow the subtree offset");
    cgl_widget_set_offset(&b.base, 0, 0);
    cgl_button_set_pressed(&b, false);
}

/* -------------------------------------------------------------------------- */
/* 4. keys need focus                                                         */
/* -------------------------------------------------------------------------- */

static void test_keys(void)
{
    static cgl_button_t b;
    cgl_event_t ev;

    cgl_button_init(&b, "k", cgl_rect_wh(20, 20, 90, 30), "OK", NULL, C_BG, C_PR, C_FG);
    cgl_button_set_on_click(&b, on_click, NULL);
    s_cb_calls = 0;

    ev_key(&ev, CGL_EV_KEY_DOWN);
    CHECK(!cgl_widget_dispatch_event(&b.base, &ev), "an unfocused button must not take the keys");
    CHECK(!cgl_button_is_pressed(&b), "an unfocused button is not pressed by a key");

    cgl_button_set_focused(&b, true);
    CHECK(cgl_button_is_focused(&b), "is_focused follows set_focused");
    CHECK(cgl_widget_dispatch_event(&b.base, &ev), "a focused button takes KEY_DOWN");
    CHECK(cgl_button_is_pressed(&b), "a focused button is pressed by KEY_DOWN");
    CHECK(s_cb_calls == 0, "KEY_DOWN does not click");

    ev_key(&ev, CGL_EV_KEY_UP);
    CHECK(cgl_widget_dispatch_event(&b.base, &ev), "a focused button takes KEY_UP");
    CHECK(s_cb_calls == 1, "KEY_UP while pressed clicks (got %d)", s_cb_calls);

    /* A KEY_UP with no press in flight is not ours. */
    CHECK(!cgl_widget_dispatch_event(&b.base, &ev), "a KEY_UP with nothing pressed is not consumed");
    CHECK(s_cb_calls == 1, "and it does not click again");
}

/* -------------------------------------------------------------------------- */
/* 5. disabled                                                                */
/* -------------------------------------------------------------------------- */

static void test_disabled(void)
{
    static cgl_button_t b;
    cgl_event_t ev;
    cgl_rect_t f = cgl_rect_wh(20, 20, 90, 30);

    cgl_button_init(&b, "d", f, "OK", NULL, C_BG, C_PR, C_FG);
    cgl_button_set_on_click(&b, on_click, NULL);
    cgl_button_set_focused(&b, true);
    s_cb_calls = 0;

    cgl_button_set_pressed(&b, true);
    cgl_button_set_disabled(&b, true);
    CHECK(cgl_button_is_disabled(&b), "is_disabled follows set_disabled");
    CHECK(!cgl_button_is_pressed(&b), "disabling clears a press that was in flight");

    ev_touch(&ev, CGL_EV_TOUCH_DOWN, f.x0 + 10, f.y0 + 10);
    CHECK(!cgl_widget_dispatch_event(&b.base, &ev), "a disabled button ignores touch");
    ev_key(&ev, CGL_EV_KEY_DOWN);
    CHECK(!cgl_widget_dispatch_event(&b.base, &ev), "a disabled button ignores keys");
    CHECK(s_cb_calls == 0, "a disabled button never clicks");

    /* It still paints, dimmed -- a button that disappears when disabled is a
       layout that moves under the user's finger. */
    scene_begin();
    render(&b.base);
    CHECK(unpainted(f) == 0u, "a disabled button still paints its whole frame");
    CHECK(PX(f.x0 + 45, f.y0 + 15) != C_BG, "a disabled button is dimmed, not the plain bg");
    CHECK(PX(f.x0 + 45, f.y0 + 15) != C_PR, "and it is not the pressed colour either");
}

/* -------------------------------------------------------------------------- */
/* 6. appearance: border as padding, gradient, caption                        */
/* -------------------------------------------------------------------------- */

static void test_appearance(void)
{
    static cgl_button_t b;
    cgl_rect_t f = cgl_rect_wh(20, 20, 90, 30);

    /* border_w is the ring and the caption inset: the ring is on the frame and
       the fill starts one pixel in. */
    cgl_button_init(&b, "a", f, NULL, NULL, C_BG, C_PR, C_FG);
    cgl_button_set_border(&b, C_BD, 2);
    scene_begin();
    render(&b.base);
    CHECK(PX(f.x0, f.y0 + 15) == C_BD, "the ring is drawn on the frame edge");
    CHECK(PX(f.x0 + 2, f.y0 + 15) == C_BG, "the fill starts inside the ring");

    /* A gradient fill: the top of the button is the near colour. */
    {
        static cgl_gradient_t g;

        cgl_gradient_init(&g, CGL_GRAD_V);
        cgl_gradient_set2(&g, CGL_RGB565(32, 32, 96), CGL_RGB565(200, 200, 255));
        cgl_button_set_border(&b, C_BD, 0);
        cgl_button_set_gradient(&b, &g);
        scene_begin();
        render(&b.base);
        CHECK(PX(f.x0 + 45, f.y0) == CGL_RGB565(32, 32, 96), "the top of a vertical ramp is the near colour");
        CHECK(PX(f.x0 + 45, f.y1) == CGL_RGB565(200, 200, 255), "the bottom is the far colour");
        cgl_button_set_gradient(&b, NULL);
    }

    /* The caption really is drawn (a button with no visible text is a panel). */
    {
        cgl_button_init(&b, "cap", f, "OK", NULL, C_BG, C_PR, C_FG);
        scene_begin();
        render(&b.base);
        {
            uint32_t fg_pixels = 0u;
            int16_t x;
            int16_t y;

            for (y = f.y0; y <= f.y1; y++)
            {
                for (x = f.x0; x <= f.x1; x++)
                {
                    if (PX(x, y) == C_FG)
                    {
                        fg_pixels++;
                    }
                }
            }
            CHECK(fg_pixels > 20u, "the caption is drawn (got %lu fg pixels)", (unsigned long)fg_pixels);
        }
    }
}

/* -------------------------------------------------------------------------- */
/* 7. setters damage only when the pixels can change                          */
/* -------------------------------------------------------------------------- */

static void test_damage(void)
{
    static cgl_button_t b;

    cgl_widget_set_damage_sink(damage_sink, NULL);
    cgl_button_init(&b, "dmg", cgl_rect_wh(0, 0, 90, 30), "OK", NULL, C_BG, C_PR, C_FG);

    s_damage_calls = 0u;
    cgl_button_set_text(&b, "OK");
    CHECK(s_damage_calls == 0u, "setting the caption it already has must not damage (%lu)",
          (unsigned long)s_damage_calls);

    cgl_button_set_text(&b, "Go");
    CHECK(s_damage_calls == 1u, "changing the caption damages once (got %lu)", (unsigned long)s_damage_calls);

    s_damage_calls = 0u;
    cgl_button_set_colors(&b, C_BG, C_PR, C_FG);
    CHECK(s_damage_calls == 0u, "re-setting the same colours must not damage");

    s_damage_calls = 0u;
    cgl_button_set_pressed(&b, true);
    CHECK(s_damage_calls == 1u, "pressing damages once (got %lu)", (unsigned long)s_damage_calls);
    cgl_button_set_pressed(&b, true);
    CHECK(s_damage_calls == 1u, "pressing again does not damage again");
    cgl_button_set_pressed(&b, false);

    cgl_widget_set_damage_sink(NULL, NULL);
}

/* -------------------------------------------------------------------------- */
/* 8. the picture                                                             */
/* -------------------------------------------------------------------------- */

/**
 * Paint a list of widgets over a background, for the gallery. The background is
 * filled first because the gallery is a picture of a page, and a page paints
 * its own background -- the buttons' `corner` colour is that background and not
 * the sentinel, so what the picture shows is what the target shows.
 */
static void render_gallery(cgl_widget_t **items, uint8_t n)
{
    int32_t i;
    uint8_t k;

    for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
    {
        s_fb[i] = CGL_CFG_BG_COLOR;
    }
    cgl_canvas_init(&s_canvas, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);
    for (k = 0u; k < n; k++)
    {
        cgl_widget_draw_tree(items[k], &s_canvas);
    }
}

static void test_gallery(void)
{
    static cgl_button_t b[5];
    static cgl_gradient_t ramp;
    cgl_widget_t *items[5];
    uint8_t i;

    cgl_gradient_init(&ramp, CGL_GRAD_V);
    (void)cgl_gradient_add_stop(&ramp, 0u, CGL_RGB565(255, 176, 32));
    (void)cgl_gradient_add_stop(&ramp, 256u, CGL_RGB565(176, 64, 0));

    cgl_button_init(&b[0], "plain", cgl_rect_wh(0, 0, 0, 0), "One", NULL, C_BG, C_PR, C_FG);
    cgl_button_init(&b[1], "round", cgl_rect_wh(0, 0, 0, 0), "Two", NULL, C_BG, C_PR, C_FG);
    cgl_button_init(&b[2], "ramp", cgl_rect_wh(0, 0, 0, 0), "Ramp", NULL, C_BG, C_PR, C_FG);
    cgl_button_init(&b[3], "press", cgl_rect_wh(0, 0, 0, 0), "Down", NULL, C_BG, C_PR, C_FG);
    cgl_button_init(&b[4], "off", cgl_rect_wh(0, 0, 0, 0), "Off", NULL, C_BG, C_PR, C_FG);

    cgl_button_set_border(&b[0], C_BD, 1);
    cgl_button_set_radius(&b[1], 7, CGL_RGB565(16, 18, 24));
    cgl_button_set_border(&b[1], C_BD, 1);
    cgl_button_set_gradient(&b[2], &ramp);
    cgl_button_set_radius(&b[2], 5, CGL_RGB565(16, 18, 24));
    cgl_button_set_radius(&b[3], 5, CGL_RGB565(16, 18, 24));
    cgl_button_set_gradient(&b[3], &ramp);
    cgl_button_set_pressed(&b[3], true);
    cgl_button_set_radius(&b[4], 5, CGL_RGB565(16, 18, 24));
    cgl_button_set_disabled(&b[4], true);

    for (i = 0u; i < 5u; i++)
    {
        items[i] = &b[i].base;
    }
    /* The gallery is laid out by cgl_layout, which is the point of having both:
       five buttons, one call, no arithmetic in the test. */
    cgl_layout_stack_equal(items, 5u, cgl_rect_wh(8, 10, 220, 150), CGL_LAYOUT_COL, 6);

    render_gallery(items, 5u);

    img_dump_ppm("build/button_test.ppm", 0, s_fb, FB_W, FB_H);
    img_dump_bmp("build/button_test.bmp", 0, s_fb, FB_W, FB_H);
}

/* -------------------------------------------------------------------------- */

int main(void)
{
    printf("button_test\n");

    test_clears_its_frame();
    test_press_state();
    test_touch();
    test_keys();
    test_disabled();
    test_appearance();
    test_damage();
    test_gallery();

    if (s_fails != 0)
    {
        printf("button_test: %d FAILURE(S)\n", s_fails);
        return 1;
    }
    printf("button_test: ok (wrote build/button_test.ppm / .bmp)\n");
    return 0;
}
