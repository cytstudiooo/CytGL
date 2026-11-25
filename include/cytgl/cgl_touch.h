// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_touch.h
  * @brief   LCD UI framework - single-finger gesture recogniser.
  *
  *  The framework already ships the raw material: `cgl_event_t` has
  *  `CGL_EV_TOUCH_DOWN / MOVE / UP`, `cgl_widget_hit_test()` answers "which
  *  widget is under this point" and `cgl_button` shows how a widget consumes a
  *  touch. What none of that gives a *page* is the question every touch UI
  *  asks next -- "was that a tap, a long press, a drag or a fling" -- and
  *  hand-rolling it per page is how five pages end up disagreeing about what a
  *  swipe is.
  *
  *  This module is that question, in one place, and it is deliberately a
  *  **pure recogniser**:
  *
  *      - it never consumes an event (see below), so a page can feed it *and*
  *        still dispatch the same event into the widget tree;
  *      - it knows nothing about widgets, canvases or pages: feed it events and
  *        a millisecond timestamp, get gestures back;
  *      - it has no timer of its own. Time is `cgl_clock_t::now_ms` (cgl_time.h),
  *        passed in by the caller, because the framework has exactly one clock
  *        and a recogniser with its own would be the second one.
  *
  *  Where it is fed from
  *  --------------------
  *  A page's `on_event` is the natural place, before it hands the event to the
  *  widget tree:
  *
  *      cgl_event_t *ev;
  *      cgl_touch_feed(&pg->touch, ev, cgl_screen_clock(ctx->screen)->now_ms);
  *      return cgl_widget_dispatch_event(pg->base.root, ev);
  *
  *  and `on_frame` advances the long-press timer:
  *
  *      cgl_touch_tick(&pg->touch, cgl_screen_clock(ctx->screen)->now_ms);
  *
  *  Both calls are safe on a board with no touch panel: the events simply never
  *  arrive, and the recogniser stays idle.
  *
  *  The gesture set
  *  ---------------
  *
  *      press ──(no move, released quickly)──────────────> TAP
  *            ├─(held past CGL_CFG_TOUCH_LONG_MS)────────> LONG_PRESS   (while held)
  *            └─(moved past CGL_CFG_TOUCH_SLOP_PX)───────> DRAG_BEGIN
  *                     then (every further move)─────────> DRAG_MOVE
  *                     and on release─────────────────────> DRAG_END
  *                          plus, if it was long **and** fast enough,
  *                          a following SWIPE_LEFT/RIGHT/UP/DOWN
  *
  *  Two decisions in that diagram are worth stating rather than leaving to be
  *  discovered:
  *
  *  1. **DRAG_END is always emitted, and a SWIPE may follow it.** A page that
  *     is dragging a slider must be able to put the value down whether the
  *     finger was flicked or lifted slowly; a page that navigates on swipes
  *     wants the fling. Emitting only one of the two would force every consumer
  *     to re-derive the other.
  *  2. **A swipe needs speed, not just distance.** `swipe_min_px` alone would
  *     call "drag a slider 200 px over a second" a swipe, so the test is
  *     `displacement >= min_px AND displacement * 1000 >= min_speed * duration`
  *     measured on the **dominant axis** only. That is the average speed over
  *     the whole gesture, which is what separates a deliberate drag from a
  *     flick. A page that owns drag-capable widgets can still be surprised by a
  *     fast drag, which is why every gesture carries the **start** coordinate:
  *     hit test it and decide.
  *
  *  Everything is single-touch. A second finger arriving during a gesture is
  *  ignored until the first one is released (there is no pinch gesture in this
  *  framework, and "which finger does this MOVE belong to" is a question a
  *  one-touch panel cannot even answer).
  *
  *  No heap, no float, no libm
  *  --------------------------
  *  The recogniser is a small state machine and a handful of comparisons. The
  *  distance used for the drag and swipe tests is the **dominant axis** of the
  *  displacement, so there is no square root anywhere in it.
  ******************************************************************************
  */
#ifndef CGL_TOUCH_H
#define CGL_TOUCH_H

#include <cytgl/cgl_types.h>
#include <cytgl/cytgl_config.h>
/* For the two navigation helpers at the bottom. The dependency points this way
   (touch -> page) on purpose: cgl_page.h must not have to know that gesture
   types exist, and a page that never includes cgl_touch.h pays nothing. */
#include <cytgl/cgl_page.h>

/* --------------------------------------------------------------------------
 * Gestures
 * ------------------------------------------------------------------------ */

typedef enum
{
    CGL_GEST_NONE = 0,     /**< no gesture (never delivered)                     */
    CGL_GEST_TAP,          /**< press and release without moving                 */
    CGL_GEST_LONG_PRESS,   /**< held past CGL_CFG_TOUCH_LONG_MS; delivered while still held */
    CGL_GEST_DRAG_BEGIN,   /**< the press turned into a drag (first move past the slop) */
    CGL_GEST_DRAG_MOVE,    /**< every further move of that drag                  */
    CGL_GEST_DRAG_END,     /**< the drag ended (always delivered after a drag)   */
    CGL_GEST_SWIPE_LEFT,   /**< a fast drag towards -x                           */
    CGL_GEST_SWIPE_RIGHT,  /**< a fast drag towards +x                           */
    CGL_GEST_SWIPE_UP,     /**< a fast drag towards -y                           */
    CGL_GEST_SWIPE_DOWN,   /**< a fast drag towards +y                           */
    CGL_GEST_COUNT
} cgl_gesture_t;

/**
 * One recognised gesture.
 *
 * `x0, y0` is where the finger went down and never changes; `x1, y1` is where it
 * is now (or was released). For a drag they differ; for a tap they are the same
 * point up to `CGL_CFG_TOUCH_SLOP_PX`, which is exactly why the start point is
 * the one to hit test with when the gesture has to be attributed to a widget.
 */
typedef struct
{
    uint8_t kind;      /**< cgl_gesture_t                                    */
    int16_t x0;        /**< press origin, screen coordinates                 */
    int16_t y0;
    int16_t x1;        /**< current / final position                         */
    int16_t y1;
    int16_t dx;        /**< x1 - x0                                          */
    int16_t dy;        /**< y1 - y0                                          */
    uint32_t dur_ms;   /**< milliseconds from the press to this gesture       */
} cgl_gesture_ev_t;

/** Called once per recognised gesture. Never called with CGL_GEST_NONE. */
typedef void (*cgl_gesture_cb_t)(const cgl_gesture_ev_t *g, void *user);

/* --------------------------------------------------------------------------
 * Recogniser
 * ------------------------------------------------------------------------ */

/** Internal phase; the field is public so a debugger (and a test) can read it. */
typedef enum
{
    CGL_TOUCH_IDLE = 0, /**< no finger down                                  */
    CGL_TOUCH_DOWN,     /**< pressed, still inside the slop                  */
    CGL_TOUCH_DRAG,     /**< pressed and moving                              */
    CGL_TOUCH_DONE      /**< consumed (long press already reported); ignore until release */
} cgl_touch_phase_t;

typedef struct
{
    cgl_gesture_cb_t cb;
    void *user;

    int16_t x0;         /**< press origin                                      */
    int16_t y0;
    int16_t x;          /**< last known position                               */
    int16_t y;
    uint32_t t0_ms;     /**< press timestamp                                   */

    uint16_t slop_px;             /**< movement that turns a press into a drag */
    uint16_t swipe_min_px;        /**< minimum dominant-axis displacement for a swipe */
    uint16_t swipe_min_speed_px_s;/**< minimum average speed for a swipe       */
    uint16_t long_ms;             /**< press duration that makes it a long press */

    uint8_t phase;      /**< cgl_touch_phase_t                                 */
    uint8_t long_fired; /**< 1 once LONG_PRESS has been delivered for this press */
    uint8_t enabled;    /**< 0 = feed() ignores everything and stays idle      */
} cgl_touch_t;

/* -------------------------------------------------------------------------- */
/* setup                                                                      */
/* -------------------------------------------------------------------------- */

/**
 * Initialise with the compile-time defaults
 * (CGL_CFG_TOUCH_SLOP_PX / _SWIPE_MIN_PX / _SWIPE_MIN_SPEED_PX_S / _LONG_MS),
 * enabled and idle. `cb` may be NULL -- a page that prefers to poll can install
 * it later, or read the phase and feed a single event at a time.
 */
void cgl_touch_init(cgl_touch_t *t, cgl_gesture_cb_t cb, void *user);

/** Replace the callback (NULL = recognise but tell nobody, which is only useful in a test). */
void cgl_touch_set_cb(cgl_touch_t *t, cgl_gesture_cb_t cb, void *user);

/**
 * Replace the four thresholds. Each one is clamped to a sane minimum (1 px for
 * the distances, 1 for the speed, 1 ms for the duration), because a threshold of
 * 0 turns the recogniser into "everything is a swipe" and nobody wants that by
 * accident. The defaults are in cytgl_config.h; a page that only wants to tune
 * one of them reads the current value back from the struct and changes that
 * field.
 */
void cgl_touch_configure(cgl_touch_t *t, uint16_t slop_px, uint16_t swipe_min_px,
                         uint16_t swipe_min_speed_px_s, uint16_t long_ms);

/**
 * Suspend / resume recognition. While disabled, `feed()` forgets any gesture in
 * progress and stays idle -- which is what a page wants while a modal is up,
 * rather than "keep tracking the finger and deliver a swipe when the modal
 * closes".
 */
void cgl_touch_set_enabled(cgl_touch_t *t, bool enabled);

/** True while a finger is down and being tracked. */
bool cgl_touch_active(const cgl_touch_t *t);

/** Drop any gesture in progress, emitting nothing. */
void cgl_touch_reset(cgl_touch_t *t);

/* -------------------------------------------------------------------------- */
/* driving                                                                    */
/* -------------------------------------------------------------------------- */

/**
 * Feed one input event. Only `CGL_EV_TOUCH_*` is looked at; every other kind is
 * ignored (a key press is not a gesture), which makes it safe to hand this
 * function the top page's whole event stream.
 *
 * **It never consumes.** The return value says "at least one gesture was
 * delivered while handling this event", which is information, not ownership: a
 * page that also has widgets in the tree should keep dispatching the event
 * afterwards. (A page that only wants gestures can of course use the return
 * value as its answer.)
 *
 * `now_ms` is a monotonic millisecond counter -- `cgl_clock_t::now_ms` is the
 * one in this project. It is only ever used through differences, so a wraparound
 * is harmless.
 */
bool cgl_touch_feed(cgl_touch_t *t, const cgl_event_t *ev, uint32_t now_ms);

/**
 * Advance the long-press timer. Call it once per frame (a page's `on_frame`) so
 * that `CGL_GEST_LONG_PRESS` arrives **while the finger is still down**, which
 * is what makes "hold to open the menu" feel right.
 *
 * A page that never calls it still gets a long press -- `feed()` recognises one
 * on release whose duration passed the threshold -- so forgetting this call
 * degrades the timing rather than losing the gesture.
 *
 * @return true when this call delivered a gesture
 */
bool cgl_touch_tick(cgl_touch_t *t, uint32_t now_ms);

/**
 * How many gestures have been delivered in total (all kinds, all instances).
 *
 * Same pattern as `cgl_widget_children_dropped()` / `cgl_button_clicks()`: it
 * turns "the swipe did not register" -- which on the target is a finger motion
 * nobody can set a breakpoint on -- into a number a host test can read.
 */
uint32_t cgl_touch_gestures(void);

/* -------------------------------------------------------------------------- */
/* integration with page navigation                                           */
/* ------------------------------------------------------------------------ */

/**
 * The pattern the manual calls "the most natural way to navigate on a phone":
 * swipe right goes back.
 *
 *     static void on_gesture(const cgl_gesture_ev_t *g, void *user)
 *     {
 *         my_page_t *pg = (my_page_t *)user;
 *         if (cgl_touch_nav_back(g, pg->nav)) { return; }
 *     }
 *
 * The transition is left to the navigator (`CGL_TRANS_AUTO`), which picks
 * SLIDE_RIGHT for a POP and SLIDE_LEFT for a PUSH -- the gesture and the picture
 * therefore agree without either of them naming a transition.
 *
 * @return true when a navigation request was really issued (the gesture was
 *         CGL_GEST_SWIPE_RIGHT **and** the navigator accepted it -- it refuses
 *         when only one page is on the stack).
 */
bool cgl_touch_nav_back(const cgl_gesture_ev_t *g, cgl_page_nav_t *nav);

/**
 * Swipe left goes deeper, into `page`. The target has to be named by the caller
 * because only a page knows its own siblings (usually through `ctx->app`).
 *
 * WARNING: as with any swipe binding, a page that also owns a drag-capable
 * widget should decide for itself -- a fast drag on a slider is a swipe by the
 * measurement this module documents. Use `g->x0, g->y0` to find out whether the
 * gesture started on the widget before letting it navigate.
 */
bool cgl_touch_nav_push(const cgl_gesture_ev_t *g, cgl_page_nav_t *nav, cgl_page_t *page);

#endif /* CGL_TOUCH_H */
