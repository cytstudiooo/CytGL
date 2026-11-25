// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    touch_host_test.c
  * @brief   Spec of the gesture recogniser (src/core/cgl_touch.c).
  *
  *  A gesture is a state machine over **time**, and time is exactly what a
  *  picture cannot show. Every assertion here is about a sequence of events at
  *  known timestamps:
  *
  *   1. **Tap vs drag** at the slop boundary, from both sides -- off by one here
  *      and either every tap becomes a micro-drag or a slow drag becomes a tap.
  *   2. **A swipe needs speed**, not just distance. Two gestures with the *same
  *      displacement* are compared: one over 150 ms (a flick) and one over 2 s (a
  *      deliberate drag). Only the first may navigate.
  *   3. **The four directions**, chosen by the dominant axis.
  *   4. **Long press arrives while the finger is down**, via `tick()`, and
  *      **exactly once** -- the release that follows must not produce a second
  *      gesture.
  *   5. **Long press degrades instead of disappearing**: a page that never calls
  *      `tick()` still gets one, on release.
  *   6. **Time wraparound.** `now_ms` is a 32-bit millisecond counter; a press
  *      that starts just before the wrap and ends just after must produce the
  *      right duration, which only holds because every use of it is a
  *      difference.
  *   7. **Single touch**: a second finger mid-gesture is ignored.
  *   8. **It never consumes, and it never eats what is not a gesture** -- a key
  *      press falls straight through.
  *   9. **The navigation helpers** really request a navigation, and only for the
  *      gesture they are about.
  *
  *  Build & run
  *  -----------
  *      cmake -B build/host -DCYTGL_BUILD_TESTS=ON
  *      cmake --build build/host
  *      ctest --test-dir build/host -R touch_test --output-on-failure
  ******************************************************************************
  */
#include <stdio.h>

#include <cytgl/cgl_touch.h>
#include <cytgl/cgl_page.h>
#include <cytgl/cgl_time.h>
#include <cytgl/cytgl_config.h>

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

#define LOG_MAX 16

static cgl_touch_t s_t;
static cgl_gesture_ev_t s_log[LOG_MAX];
static uint8_t s_n;

static void on_gesture(const cgl_gesture_ev_t *g, void *user)
{
    if (s_n < LOG_MAX)
    {
        s_log[s_n] = *g;
        s_n++;
    }
    (void)user;
}

static void log_reset(void)
{
    s_n = 0u;
}

/** The `i`-th delivered gesture, or a NONE placeholder when there is none. */
static cgl_gesture_ev_t logged(uint8_t i)
{
    cgl_gesture_ev_t none;

    none.kind = (uint8_t)CGL_GEST_NONE;
    none.x0 = 0;
    none.y0 = 0;
    none.x1 = 0;
    none.y1 = 0;
    none.dx = 0;
    none.dy = 0;
    none.dur_ms = 0u;
    return (i < s_n) ? s_log[i] : none;
}

static void touch_begin(void)
{
    cgl_touch_init(&s_t, on_gesture, NULL);
    log_reset();
}

static bool feed(uint8_t kind, int16_t x, int16_t y, uint32_t now_ms)
{
    cgl_event_t ev;

    ev.kind = kind;
    ev.key = 0u;
    ev.x = x;
    ev.y = y;
    ev.hold_ms = 0u;
    return cgl_touch_feed(&s_t, &ev, now_ms);
}

static bool feed_key(uint8_t kind, uint32_t now_ms)
{
    cgl_event_t ev;

    ev.kind = kind;
    ev.key = 0u;
    ev.x = 0;
    ev.y = 0;
    ev.hold_ms = 0u;
    return cgl_touch_feed(&s_t, &ev, now_ms);
}

/** Names the kind so a failing assertion reads like a sentence. */
static const char *kind_name(uint8_t k)
{
    switch ((cgl_gesture_t)k)
    {
    case CGL_GEST_TAP:
        return "TAP";
    case CGL_GEST_LONG_PRESS:
        return "LONG_PRESS";
    case CGL_GEST_DRAG_BEGIN:
        return "DRAG_BEGIN";
    case CGL_GEST_DRAG_MOVE:
        return "DRAG_MOVE";
    case CGL_GEST_DRAG_END:
        return "DRAG_END";
    case CGL_GEST_SWIPE_LEFT:
        return "SWIPE_LEFT";
    case CGL_GEST_SWIPE_RIGHT:
        return "SWIPE_RIGHT";
    case CGL_GEST_SWIPE_UP:
        return "SWIPE_UP";
    case CGL_GEST_SWIPE_DOWN:
        return "SWIPE_DOWN";
    default:
        return "NONE";
    }
}

static void expect(uint8_t i, uint8_t kind, const char *what)
{
    CHECK(logged(i).kind == kind, "%s: gesture %u is %s, want %s", what, (unsigned)i,
          kind_name(logged(i).kind), kind_name(kind));
}

/* -------------------------------------------------------------------------- */
/* 1. tap and the slop boundary                                               */
/* -------------------------------------------------------------------------- */

static void test_tap(void)
{
    int16_t slop = (int16_t)CGL_CFG_TOUCH_SLOP_PX;

    /* A still finger: one tap, and the duration is the press's. */
    touch_begin();
    (void)feed(CGL_EV_TOUCH_DOWN, 100, 50, 1000u);
    CHECK(cgl_touch_active(&s_t), "a press makes the recogniser active");
    (void)feed(CGL_EV_TOUCH_UP, 100, 50, 1040u);
    CHECK(s_n == 1u, "press and release is one gesture (got %u)", (unsigned)s_n);
    expect(0u, (uint8_t)CGL_GEST_TAP, "still finger");
    CHECK(logged(0u).dur_ms == 40u, "the tap carries its duration (got %lu)",
          (unsigned long)logged(0u).dur_ms);
    CHECK(!cgl_touch_active(&s_t), "the release ends the gesture");

    /* Inside the slop: still a tap. */
    touch_begin();
    (void)feed(CGL_EV_TOUCH_DOWN, 100, 50, 0u);
    CHECK(!feed(CGL_EV_TOUCH_MOVE, (int16_t)(100 + slop), 50, 20u),
          "a move inside the slop delivers nothing");
    (void)feed(CGL_EV_TOUCH_UP, (int16_t)(100 + slop), 50, 40u);
    expect(0u, (uint8_t)CGL_GEST_TAP, "one pixel inside the slop");

    /* One pixel past it: a drag. */
    touch_begin();
    (void)feed(CGL_EV_TOUCH_DOWN, 100, 50, 0u);
    CHECK(feed(CGL_EV_TOUCH_MOVE, (int16_t)(100 + slop + 1), 50, 20u),
          "a move past the slop delivers a gesture");
    (void)feed(CGL_EV_TOUCH_UP, (int16_t)(100 + slop + 1), 50, 40u);
    expect(0u, (uint8_t)CGL_GEST_DRAG_BEGIN, "one pixel past the slop");
    expect(1u, (uint8_t)CGL_GEST_DRAG_END, "one pixel past the slop (end)");
    CHECK(s_n == 2u, "a short drag is BEGIN + END and nothing else (got %u)", (unsigned)s_n);

    /* A release with no press is not ours. */
    touch_begin();
    CHECK(!feed(CGL_EV_TOUCH_UP, 10, 10, 100u), "a release with no press is not a gesture");
    CHECK(s_n == 0u, "and it delivers nothing");
}

/* -------------------------------------------------------------------------- */
/* 2. drag: begin once, move per event                                        */
/* -------------------------------------------------------------------------- */

static void test_drag(void)
{
    /* Deliberately **slow** (100 ms between samples): a gesture this far would
       otherwise also qualify as a swipe, and this test is about the drag
       bookkeeping, not about the fling verdict. */
    touch_begin();
    (void)feed(CGL_EV_TOUCH_DOWN, 100, 100, 0u);
    (void)feed(CGL_EV_TOUCH_MOVE, 120, 100, 100u);
    (void)feed(CGL_EV_TOUCH_MOVE, 140, 110, 200u);
    (void)feed(CGL_EV_TOUCH_MOVE, 160, 120, 300u);
    (void)feed(CGL_EV_TOUCH_UP, 160, 120, 400u);
    expect(0u, (uint8_t)CGL_GEST_DRAG_BEGIN, "drag");
    expect(1u, (uint8_t)CGL_GEST_DRAG_MOVE, "drag");
    expect(2u, (uint8_t)CGL_GEST_DRAG_MOVE, "drag");
    expect(3u, (uint8_t)CGL_GEST_DRAG_END, "drag");
    CHECK(s_n == 4u, "one BEGIN, one MOVE per event, one END (got %u)", (unsigned)s_n);
    CHECK(logged(0u).dx == 20 && logged(0u).dy == 0, "BEGIN carries the first displacement");
    CHECK(logged(2u).dx == 60 && logged(2u).dy == 20, "MOVE carries the displacement from the press");
    CHECK(logged(2u).x0 == 100 && logged(2u).y0 == 100, "the press origin never moves");
    CHECK(logged(2u).x1 == 160 && logged(2u).y1 == 120, "x1/y1 is where the finger is now");
}

/* -------------------------------------------------------------------------- */
/* 3. swipes: speed, not distance                                             */
/* -------------------------------------------------------------------------- */

typedef struct
{
    const char *what;
    int16_t from_x;
    int16_t from_y;
    int16_t to_x;
    int16_t to_y;
    uint32_t dur_ms;
    uint8_t want;
} swipe_case_t;

static void test_swipes(void)
{
    static const swipe_case_t cases[] = {
        { "fast flick left", 200, 80, 100, 80, 150u, (uint8_t)CGL_GEST_SWIPE_LEFT },
        { "fast flick right", 100, 80, 200, 80, 150u, (uint8_t)CGL_GEST_SWIPE_RIGHT },
        { "fast flick up", 160, 140, 160, 40, 150u, (uint8_t)CGL_GEST_SWIPE_UP },
        { "fast flick down", 160, 40, 160, 140, 150u, (uint8_t)CGL_GEST_SWIPE_DOWN },
        /* Same 100 px of travel, twenty times slower: a deliberate drag, and a
           page that navigated on it would be unusable. */
        { "slow drag", 200, 80, 100, 80, 2000u, (uint8_t)CGL_GEST_NONE },
        /* Fast but short: below the distance threshold. */
        { "fast twitch", 160, 80, 150, 80, 20u, (uint8_t)CGL_GEST_NONE },
    };
    uint8_t i;

    for (i = 0u; i < (uint8_t)(sizeof(cases) / sizeof(cases[0])); i++)
    {
        const swipe_case_t *k = &cases[i];
        uint32_t mid = k->dur_ms / 2u;

        touch_begin();
        (void)feed(CGL_EV_TOUCH_DOWN, k->from_x, k->from_y, 5000u);
        (void)feed(CGL_EV_TOUCH_MOVE, k->to_x, k->to_y, 5000u + mid);
        (void)feed(CGL_EV_TOUCH_UP, k->to_x, k->to_y, 5000u + k->dur_ms);

        /* Whatever the verdict, the drag itself must always be reported: a
           slider has to be able to put its value down. */
        expect(0u, (uint8_t)CGL_GEST_DRAG_BEGIN, k->what);
        expect(1u, (uint8_t)CGL_GEST_DRAG_END, k->what);
        if (k->want == (uint8_t)CGL_GEST_NONE)
        {
            CHECK(s_n == 2u, "%s must not be a swipe (got %u gestures, last %s)", k->what,
                  (unsigned)s_n, kind_name(logged(s_n ? (uint8_t)(s_n - 1u) : 0u).kind));
        }
        else
        {
            CHECK(s_n == 3u, "%s must deliver exactly one swipe (got %u)", k->what, (unsigned)s_n);
            expect(2u, k->want, k->what);
        }
    }

    /* The dominant axis decides, and a diagonal that is mostly vertical is a
       vertical swipe even though it also moved a long way horizontally. */
    touch_begin();
    (void)feed(CGL_EV_TOUCH_DOWN, 160, 140, 0u);
    (void)feed(CGL_EV_TOUCH_MOVE, 100, 40, 60u);
    (void)feed(CGL_EV_TOUCH_UP, 100, 40, 120u);
    expect(2u, (uint8_t)CGL_GEST_SWIPE_UP, "a mostly-vertical diagonal");
}

/* -------------------------------------------------------------------------- */
/* 4. long press                                                              */
/* -------------------------------------------------------------------------- */

static void test_long_press(void)
{
    /* tick() delivers it while the finger is still down, and exactly once. */
    touch_begin();
    (void)feed(CGL_EV_TOUCH_DOWN, 50, 50, 1000u);
    CHECK(!cgl_touch_tick(&s_t, 1000u + (uint32_t)CGL_CFG_TOUCH_LONG_MS - 1u),
          "one millisecond early is not a long press");
    CHECK(s_n == 0u, "and nothing was delivered");
    CHECK(cgl_touch_tick(&s_t, 1000u + (uint32_t)CGL_CFG_TOUCH_LONG_MS),
          "at the threshold the long press fires");
    CHECK(s_n == 1u, "exactly once (got %u)", (unsigned)s_n);
    expect(0u, (uint8_t)CGL_GEST_LONG_PRESS, "long press");
    CHECK(!cgl_touch_tick(&s_t, 1000u + 5000u), "and not again while it is still held");
    CHECK(s_n == 1u, "still exactly one gesture");

    /* The release that ends a long press is the end of that gesture, not a tap. */
    (void)feed(CGL_EV_TOUCH_UP, 50, 50, 1000u + 6000u);
    CHECK(s_n == 1u, "the release after a long press delivers nothing (got %u)", (unsigned)s_n);
    (void)feed(CGL_EV_TOUCH_MOVE, 60, 50, 1000u + 6100u);
    CHECK(s_n == 1u, "and neither does a move, the gesture is over");

    /* A finger that is moving is not "holding": no long press mid-drag. */
    touch_begin();
    (void)feed(CGL_EV_TOUCH_DOWN, 50, 50, 0u);
    (void)feed(CGL_EV_TOUCH_MOVE, 200, 50, 10u);
    expect(0u, (uint8_t)CGL_GEST_DRAG_BEGIN, "long press during a drag");
    CHECK(!cgl_touch_tick(&s_t, 5000u), "a dragging finger cannot become a long press");
    (void)feed(CGL_EV_TOUCH_UP, 200, 50, 5010u);

    /* Degradation: a page that never calls tick() still gets one, on release. */
    touch_begin();
    (void)feed(CGL_EV_TOUCH_DOWN, 50, 50, 0u);
    (void)feed(CGL_EV_TOUCH_UP, 50, 50, (uint32_t)CGL_CFG_TOUCH_LONG_MS + 10u);
    CHECK(s_n == 1u, "without tick() the long press still arrives (got %u)", (unsigned)s_n);
    expect(0u, (uint8_t)CGL_GEST_LONG_PRESS, "long press without tick()");
}

/* -------------------------------------------------------------------------- */
/* 5. time wraparound                                                         */
/* -------------------------------------------------------------------------- */

static void test_wraparound(void)
{
    /* A press a moment before the counter wraps and a release a moment after:
       the duration must be the difference, not a huge number. */
    const uint32_t before_wrap = 0xFFFFFFFFu - 100u;

    touch_begin();
    (void)feed(CGL_EV_TOUCH_DOWN, 10, 10, before_wrap);
    (void)feed(CGL_EV_TOUCH_UP, 10, 10, 40u); /* 141 ms later, modulo 2^32 */
    CHECK(s_n == 1u, "a gesture across the wrap is still one gesture");
    CHECK(logged(0u).dur_ms == 141u,
          "the duration across a wraparound is the difference (got %lu, want 141)",
          (unsigned long)logged(0u).dur_ms);

    /* The long-press threshold has to survive it too. */
    touch_begin();
    (void)feed(CGL_EV_TOUCH_DOWN, 10, 10, before_wrap);
    CHECK(cgl_touch_tick(&s_t, (uint32_t)CGL_CFG_TOUCH_LONG_MS),
          "a long press that spans the wrap still fires");
    (void)feed(CGL_EV_TOUCH_UP, 10, 10, (uint32_t)CGL_CFG_TOUCH_LONG_MS + 1u);
    CHECK(s_n == 1u, "and its release is still swallowed");
}

/* -------------------------------------------------------------------------- */
/* 6. single touch, ignored input, suspend                                    */
/* -------------------------------------------------------------------------- */

static void test_isolation(void)
{
    /* A second finger mid-gesture is ignored: the first one keeps the gesture. */
    touch_begin();
    (void)feed(CGL_EV_TOUCH_DOWN, 10, 10, 0u);
    (void)feed(CGL_EV_TOUCH_DOWN, 200, 100, 5u);
    (void)feed(CGL_EV_TOUCH_UP, 200, 100, 30u);
    CHECK(s_n == 1u, "the second finger's release still ends the one gesture (got %u)", (unsigned)s_n);
    CHECK(logged(0u).x0 == 10 && logged(0u).x0 != 200, "the gesture belongs to the first finger");

    /* Keys and BACK are none of a gesture recogniser's business -- and it must
       not consume them, or the page would never see its own key. */
    touch_begin();
    CHECK(!feed_key(CGL_EV_KEY_DOWN, 0u), "a key press is not consumed");
    CHECK(!feed_key(CGL_EV_KEY_LONG, 0u), "a long key press is not consumed");
    CHECK(!feed_key(CGL_EV_BACK, 0u), "BACK is not consumed");
    CHECK(s_n == 0u, "and none of them is a gesture");

    /* Suspending forgets a gesture in flight rather than pausing it. */
    touch_begin();
    (void)feed(CGL_EV_TOUCH_DOWN, 10, 10, 0u);
    (void)feed(CGL_EV_TOUCH_MOVE, 100, 10, 10u);
    CHECK(cgl_touch_active(&s_t), "a drag is in flight");
    cgl_touch_set_enabled(&s_t, false);
    CHECK(!cgl_touch_active(&s_t), "disabling drops it");
    (void)feed(CGL_EV_TOUCH_UP, 100, 10, 20u);
    CHECK(s_n == 1u, "and the release that follows does not close it (got %u)", (unsigned)s_n);
    cgl_touch_set_enabled(&s_t, true);
    (void)feed(CGL_EV_TOUCH_DOWN, 10, 10, 30u);
    CHECK(cgl_touch_active(&s_t), "re-enabling works");
}

/* -------------------------------------------------------------------------- */
/* 7. the navigation helpers                                                  */
/* -------------------------------------------------------------------------- */

static cgl_page_t s_p1;
static cgl_page_t s_p2;
static cgl_page_t s_p3; /* never pushed: the only legal PUSH target */
static cgl_page_nav_t s_nav;
static cgl_clock_t s_clk;

static void test_nav_helpers(void)
{
    static const cgl_page_vt_t page_vt = { .type = "touch_test.page" };

    cgl_page_nav_init(&s_nav, "touch_test.nav",
                      cgl_rect(0, 0, (int16_t)(CGL_CFG_SCREEN_W - 1),
                               (int16_t)(CGL_CFG_SCREEN_H - 1)));
    cgl_page_init(&s_p1, &page_vt, "p1", NULL);
    cgl_page_init(&s_p2, &page_vt, "p2", NULL);
    cgl_page_init(&s_p3, &page_vt, "p3", NULL);
    cgl_clock_init(&s_clk, CGL_CFG_CLOCK_STEP_MS, CGL_CLOCK_DEFAULT_MAX_DT_MS);

    CHECK(cgl_page_nav_reset(&s_nav, &s_p1), "the first page is accepted");
    cgl_clock_begin(&s_clk, 16u);
    cgl_page_nav_frame(&s_nav, &s_clk);
    CHECK(cgl_page_nav_depth(&s_nav) == 1u, "the stack has one page");

    CHECK(cgl_page_nav_push(&s_nav, &s_p2), "a second page is accepted");
    cgl_clock_begin(&s_clk, 16u);
    cgl_page_nav_frame(&s_nav, &s_clk);
    CHECK(cgl_page_nav_depth(&s_nav) == 2u, "and it is on the stack after the frame boundary");

    /* Swipe right goes back. */
    {
        cgl_gesture_ev_t g = logged(0u);

        g.kind = (uint8_t)CGL_GEST_SWIPE_RIGHT;
        CHECK(cgl_touch_nav_back(&g, &s_nav), "a swipe right requests a POP");
        CHECK(cgl_page_nav_pending(&s_nav), "and the request is pending");
    }

    /* Anything that is not the gesture it is about does nothing. */
    {
        cgl_gesture_ev_t g = logged(0u);

        g.kind = (uint8_t)CGL_GEST_SWIPE_LEFT;
        CHECK(!cgl_touch_nav_back(&g, &s_nav), "a swipe left is not a POP");
        g.kind = (uint8_t)CGL_GEST_TAP;
        CHECK(!cgl_touch_nav_back(&g, &s_nav), "a tap is not a POP");
        CHECK(!cgl_touch_nav_back(NULL, &s_nav), "a NULL gesture is not a POP");
        CHECK(!cgl_touch_nav_back(&g, NULL), "a NULL navigator is not a POP");

        g.kind = (uint8_t)CGL_GEST_SWIPE_LEFT;
        CHECK(cgl_touch_nav_push(&g, &s_nav, &s_p3), "a swipe left requests a PUSH");
        g.kind = (uint8_t)CGL_GEST_SWIPE_RIGHT;
        CHECK(!cgl_touch_nav_push(&g, &s_nav, &s_p3), "a swipe right is not a PUSH");
        CHECK(!cgl_touch_nav_push(&g, &s_nav, NULL), "a NULL target is not a PUSH");
        /* A page that is already on the stack is refused by the navigator, and
           the helper passes that refusal straight back to the caller. */
        g.kind = (uint8_t)CGL_GEST_SWIPE_LEFT;
        CHECK(!cgl_touch_nav_push(&g, &s_nav, &s_p1), "a page already on the stack is refused");
    }
}

/* -------------------------------------------------------------------------- */

int main(void)
{
    printf("touch_test\n");

    test_tap();
    test_drag();
    test_swipes();
    test_long_press();
    test_wraparound();
    test_isolation();
    test_nav_helpers();

    if (s_fails != 0)
    {
        printf("touch_test: %d FAILURE(S)\n", s_fails);
        return 1;
    }
    printf("touch_test: ok (gestures: %lu)\n", (unsigned long)cgl_touch_gestures());
    return 0;
}
