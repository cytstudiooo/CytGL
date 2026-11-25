// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_touch.c
  * @brief   LCD UI framework - single-finger gesture recogniser.
  *
  *  See cgl_touch.h for the state machine and for the two decisions in it that
  *  are choices rather than consequences (DRAG_END always precedes a possible
  *  SWIPE, and a swipe needs speed and not just distance). Two implementation
  *  notes belong here.
  *
  *  Time is only ever used through differences
  *  ------------------------------------------
  *  `now_ms` walks into this file from `cgl_clock_t::now_ms`, which is
  *  monotonic but wraps every 49.7 days. Every use of it is `now - t0` in
  *  **unsigned** arithmetic, which is exactly right across a wrap: the
  *  difference is still the elapsed time as long as no single gesture lasts
  *  longer than the wrap period. There is deliberately no "is the clock newer
  *  than the press" comparison anywhere -- that comparison is what turns a
  *  wraparound into a lost gesture.
  *
  *  The distance tests use the dominant axis
  *  ----------------------------------------
  *  Both the slop test and the swipe test use `max(|dx|, |dy|)` rather than the
  *  Euclidean length. It is monotone in the same way for the purpose of "has the
  *  finger moved far enough", it is what the swipe classification needs anyway
  *  (which axis dominated), and it keeps `cgl_math_isqrt()` -- and therefore a
  *  square root per move event -- out of a path that runs at touch sample rate
  *  rather than frame rate.
  ******************************************************************************
  */
#include <cytgl/cgl_touch.h>

/* -------------------------------------------------------------------------- */
/* counters                                                                   */
/* -------------------------------------------------------------------------- */

static uint32_t s_gestures = 0u;

uint32_t cgl_touch_gestures(void)
{
    return s_gestures;
}

/* -------------------------------------------------------------------------- */
/* helpers                                                                    */
/* -------------------------------------------------------------------------- */

static int32_t touch__abs32(int32_t v)
{
    return (v < 0) ? -v : v;
}

/** Dominant-axis displacement from the press origin. */
static int32_t touch__moved(const cgl_touch_t *t)
{
    int32_t dx = touch__abs32((int32_t)t->x - (int32_t)t->x0);
    int32_t dy = touch__abs32((int32_t)t->y - (int32_t)t->y0);

    return (dx >= dy) ? dx : dy;
}

/**
 * Deliver one gesture at the **last known** position.
 *
 * The callback is allowed to re-enter `cgl_touch_feed()` / `cgl_touch_tick()`
 * (a handler that navigates away can, in principle, cause another event to be
 * processed), so the phase is written by the caller **before** the callback runs
 * and nothing here reads state that the callback could have changed.
 */
static void touch__emit(cgl_touch_t *t, uint8_t kind, uint32_t now_ms)
{
    cgl_gesture_ev_t g;

    g.kind = kind;
    g.x0 = t->x0;
    g.y0 = t->y0;
    g.x1 = t->x;
    g.y1 = t->y;
    g.dx = (int16_t)(t->x - t->x0);
    g.dy = (int16_t)(t->y - t->y0);
    g.dur_ms = now_ms - t->t0_ms;

    s_gestures++;
    if (t->cb != NULL)
    {
        t->cb(&g, t->user);
    }
}

/**
 * Which swipe (if any) the gesture that just ended was, or CGL_GEST_NONE.
 *
 * The speed test is `displacement * 1000 >= speed * duration` rather than a
 * division, because a division here would need a zero guard and would truncate
 * away exactly the fast/slow boundary the threshold is about. The guard that
 * makes the multiply safe is the duration cap: a gesture held for a minute is
 * not a fling at any speed, and rejecting it there keeps
 * `min_speed * duration` under 2^32 for every value the config can hold.
 */
static uint8_t touch__fit_swipe(const cgl_touch_t *t, uint32_t now_ms)
{
    int32_t dx = (int32_t)t->x - (int32_t)t->x0;
    int32_t dy = (int32_t)t->y - (int32_t)t->y0;
    int32_t adx = touch__abs32(dx);
    int32_t ady = touch__abs32(dy);
    int32_t d = (adx >= ady) ? adx : ady;
    uint32_t dur = now_ms - t->t0_ms;

    if (d < (int32_t)t->swipe_min_px)
    {
        return (uint8_t)CGL_GEST_NONE;
    }
    if (dur >= 60000u)
    {
        return (uint8_t)CGL_GEST_NONE; /* far too slow to be a flick */
    }
    if ((dur != 0u) &&
        (((uint32_t)d * 1000u) < ((uint32_t)t->swipe_min_speed_px_s * dur)))
    {
        return (uint8_t)CGL_GEST_NONE;
    }

    if (adx >= ady)
    {
        return (uint8_t)((dx < 0) ? CGL_GEST_SWIPE_LEFT : CGL_GEST_SWIPE_RIGHT);
    }
    return (uint8_t)((dy < 0) ? CGL_GEST_SWIPE_UP : CGL_GEST_SWIPE_DOWN);
}

/* -------------------------------------------------------------------------- */
/* setup                                                                      */
/* -------------------------------------------------------------------------- */

void cgl_touch_init(cgl_touch_t *t, cgl_gesture_cb_t cb, void *user)
{
    if (t == NULL)
    {
        return;
    }
    t->cb = cb;
    t->user = user;
    t->x0 = 0;
    t->y0 = 0;
    t->x = 0;
    t->y = 0;
    t->t0_ms = 0u;
    t->slop_px = (uint16_t)CGL_CFG_TOUCH_SLOP_PX;
    t->swipe_min_px = (uint16_t)CGL_CFG_TOUCH_SWIPE_MIN_PX;
    t->swipe_min_speed_px_s = (uint16_t)CGL_CFG_TOUCH_SWIPE_MIN_SPEED_PX_S;
    t->long_ms = (uint16_t)CGL_CFG_TOUCH_LONG_MS;
    t->phase = (uint8_t)CGL_TOUCH_IDLE;
    t->long_fired = 0u;
    t->enabled = 1u;
}

void cgl_touch_set_cb(cgl_touch_t *t, cgl_gesture_cb_t cb, void *user)
{
    if (t != NULL)
    {
        t->cb = cb;
        t->user = user;
    }
}

void cgl_touch_configure(cgl_touch_t *t, uint16_t slop_px, uint16_t swipe_min_px,
                         uint16_t swipe_min_speed_px_s, uint16_t long_ms)
{
    if (t == NULL)
    {
        return;
    }
    /* Zero is turned into one rather than accepted: a slop of 0 calls every
       one-pixel jitter a drag, a swipe distance of 0 makes every drag a swipe,
       and a long-press time of 0 fires LONG_PRESS on the press itself. All
       three are "the feature silently cannot work", so the setter refuses to
       produce them. */
    t->slop_px = (slop_px == 0u) ? 1u : slop_px;
    t->swipe_min_px = (swipe_min_px == 0u) ? 1u : swipe_min_px;
    t->swipe_min_speed_px_s = (swipe_min_speed_px_s == 0u) ? 1u : swipe_min_speed_px_s;
    t->long_ms = (long_ms == 0u) ? 1u : long_ms;
}

void cgl_touch_set_enabled(cgl_touch_t *t, bool enabled)
{
    if (t == NULL)
    {
        return;
    }
    if (enabled)
    {
        t->enabled = 1u;
        return;
    }
    t->enabled = 0u;
    /* Forget the gesture in progress rather than pausing it: resuming a half
       finished drag after a modal closed would deliver a DRAG_END (or a swipe)
       for a movement the user made against a different screen. */
    cgl_touch_reset(t);
}

bool cgl_touch_active(const cgl_touch_t *t)
{
    return (t != NULL) && (t->phase != (uint8_t)CGL_TOUCH_IDLE);
}

void cgl_touch_reset(cgl_touch_t *t)
{
    if (t == NULL)
    {
        return;
    }
    t->phase = (uint8_t)CGL_TOUCH_IDLE;
    t->long_fired = 0u;
}

/* -------------------------------------------------------------------------- */
/* driving                                                                    */
/* -------------------------------------------------------------------------- */

bool cgl_touch_feed(cgl_touch_t *t, const cgl_event_t *ev, uint32_t now_ms)
{
    uint32_t before;

    if ((t == NULL) || (ev == NULL))
    {
        return false;
    }
    if (t->enabled == 0u)
    {
        cgl_touch_reset(t);
        return false;
    }

    before = s_gestures;

    switch (ev->kind)
    {
    case CGL_EV_TOUCH_DOWN:
        if (t->phase != (uint8_t)CGL_TOUCH_IDLE)
        {
            /* Single touch: a second finger arriving mid-gesture is ignored
               (see the header). The first finger keeps the gesture. */
            break;
        }
        t->x0 = ev->x;
        t->y0 = ev->y;
        t->x = ev->x;
        t->y = ev->y;
        t->t0_ms = now_ms;
        t->long_fired = 0u;
        t->phase = (uint8_t)CGL_TOUCH_DOWN;
        break;

    case CGL_EV_TOUCH_MOVE:
        if (t->phase == (uint8_t)CGL_TOUCH_DONE)
        {
            break; /* the gesture was already reported; the finger is "used up" */
        }
        if (t->phase == (uint8_t)CGL_TOUCH_IDLE)
        {
            break;
        }
        t->x = ev->x;
        t->y = ev->y;
        if (t->phase == (uint8_t)CGL_TOUCH_DOWN)
        {
            if (touch__moved(t) > (int32_t)t->slop_px)
            {
                t->phase = (uint8_t)CGL_TOUCH_DRAG;
                touch__emit(t, (uint8_t)CGL_GEST_DRAG_BEGIN, now_ms);
            }
            break;
        }
        touch__emit(t, (uint8_t)CGL_GEST_DRAG_MOVE, now_ms);
        break;

    case CGL_EV_TOUCH_UP:
        if (t->phase == (uint8_t)CGL_TOUCH_IDLE)
        {
            break; /* a release that never had a press is not ours */
        }
        t->x = ev->x;
        t->y = ev->y;
        {
            uint8_t phase = t->phase;

            /* Cleared before the callbacks run: a handler may feed the next
               event (a page change can flush input), and it must see "idle". */
            t->phase = (uint8_t)CGL_TOUCH_IDLE;

            if (phase == (uint8_t)CGL_TOUCH_DONE)
            {
                /* The long press was already delivered while the finger was
                   down; the release is the end of that gesture, not a new one. */
                break;
            }
            if (phase == (uint8_t)CGL_TOUCH_DOWN)
            {
                if ((now_ms - t->t0_ms) >= (uint32_t)t->long_ms)
                {
                    /* The graceful degradation documented on cgl_touch_tick():
                       a page that never calls tick() still gets its long press,
                       it just arrives on release instead of at the threshold. */
                    touch__emit(t, (uint8_t)CGL_GEST_LONG_PRESS, now_ms);
                    break;
                }
                touch__emit(t, (uint8_t)CGL_GEST_TAP, now_ms);
                break;
            }
            /* CGL_TOUCH_DRAG: the drag ends, and a fast one is also a swipe. */
            touch__emit(t, (uint8_t)CGL_GEST_DRAG_END, now_ms);
            {
                uint8_t swipe = touch__fit_swipe(t, now_ms);

                if (swipe != (uint8_t)CGL_GEST_NONE)
                {
                    touch__emit(t, swipe, now_ms);
                }
            }
        }
        break;

    default:
        /* Keys, BACK and anything added later: a gesture recogniser is neither
           interested nor allowed to consume them, so this is a no-op and not an
           error. */
        break;
    }

    return s_gestures != before;
}

bool cgl_touch_tick(cgl_touch_t *t, uint32_t now_ms)
{
    if ((t == NULL) || (t->enabled == 0u))
    {
        return false;
    }
    if (t->phase != (uint8_t)CGL_TOUCH_DOWN)
    {
        /* Only a press that has not turned into a drag can become a long press:
           a finger that is moving is scrolling or dragging, and popping a menu
           in the middle of that is the classic misfire. */
        return false;
    }
    if ((now_ms - t->t0_ms) < (uint32_t)t->long_ms)
    {
        return false;
    }
    t->long_fired = 1u;
    t->phase = (uint8_t)CGL_TOUCH_DONE;
    touch__emit(t, (uint8_t)CGL_GEST_LONG_PRESS, now_ms);
    return true;
}

/* -------------------------------------------------------------------------- */
/* integration with page navigation                                           */
/* -------------------------------------------------------------------------- */

bool cgl_touch_nav_back(const cgl_gesture_ev_t *g, cgl_page_nav_t *nav)
{
    if ((g == NULL) || (nav == NULL) || (g->kind != (uint8_t)CGL_GEST_SWIPE_RIGHT))
    {
        return false;
    }
    return cgl_page_nav_back(nav);
}

bool cgl_touch_nav_push(const cgl_gesture_ev_t *g, cgl_page_nav_t *nav, cgl_page_t *page)
{
    if ((g == NULL) || (nav == NULL) || (page == NULL) ||
        (g->kind != (uint8_t)CGL_GEST_SWIPE_LEFT))
    {
        return false;
    }
    return cgl_page_nav_push(nav, page);
}
