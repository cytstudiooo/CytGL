// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_slider.h
  * @brief   LCD UI framework - draggable slider widget.
  *
  *  A slider is a bar you can push. Where `cgl_bar` answers "how far along is
  *  this value", a slider answers "which value is the finger on" -- so it is the
  *  first widget in the framework that runs the value <-> pixel mapping in
  *  **both** directions, and it does it through the same two shared primitives a
  *  bar uses (`cgl_math_frac_q8()` and its inverse `cgl_math_value_q8()`), which
  *  is what makes its handle sit exactly where a bar would draw the same value.
  *
  *  Shape
  *  -----
  *  Everything is drawn with the framework's round-capped stroke
  *  (`cgl_canvas_line_thick()`), which is already an antialiased capsule:
  *
  *      groove   a capsule from the left end of the travel to the right one
  *      fill     the same capsule, cut short at the handle
  *      handle   a capsule across the travel (or a dot, if it is as short as it
  *               is thick)
  *
  *  so there is no rounded-rectangle code here and every edge is smooth on a
  *  250 dpi panel. The price is the documented one of the antialiased
  *  primitives: cost proportional to the stroke's area, and edges that are
  *  blends rather than exact colours (`tests/slider_host_test.c` asserts on the
  *  interiors for that reason).
  *
  *  Interaction
  *  -----------
  *  Touch only, and deliberately without modifiers:
  *
  *      TOUCH_DOWN inside the frame   grab and jump to that position
  *      TOUCH_MOVE while grabbed      follow the finger
  *      TOUCH_UP                      release
  *
  *  **Touching anywhere on the frame jumps to that point.** The alternative
  *  ("only the handle grabs, the track pages by a fixed step") is what a
  *  desktop scrollbar does, and it is the wrong model under a finger: the user
  *  is pointing at the value they want, not at the handle. It also makes the
  *  widget behave identically whether the handle is 2 px or 20 px wide.
  *
  *  There is **no key handling**, because the framework has no key code for
  *  "left" and "right" (see `cgl_button.h` on focus). A single-key board drives
  *  a slider through `cgl_slider_nudge()` from the page's own key handling,
  *  which keeps the decision "does a tap mean +1 or +10" where it belongs: in
  *  the page, which is the only thing that knows what the slider is for.
  *
  *  `on_change` fires on **user** movement only
  *  ------------------------------------------
  *  Dragging, and `cgl_slider_nudge()`, call the callback; `cgl_slider_set_value()`
  *  does not. That split is what lets a page keep a slider in step with its data
  *  model -- the model writes through `set_value()` -- without the round trip
  *  coming back as a "the user changed it" event and sending the value out again.
  *
  *  Self-clearing
  *  -------------
  *  `bg` fills the **whole frame**, not just the groove: the widget is usually
  *  taller than the track it draws, and the framework paints no background for a
  *  widget (a band renderer has no previous frame to compare against).
  ******************************************************************************
  */
#ifndef CGL_SLIDER_H
#define CGL_SLIDER_H

#include <cytgl/cgl_widget.h>
/* cgl_bar_orient_t (CGL_BAR_HORIZONTAL / CGL_BAR_VERTICAL) -- the slider has the
   same two orientations as the bar, and there is deliberately only one such enum
   in the framework (the same rule cgl_button follows for cgl_align_t). A page
   that switches a bar to vertical and a slider next to it to "the vertical one"
   must not have to convert between two spellings of the same idea. */
#include <cytgl/cgl_bar.h>
#include <cytgl/cytgl_config.h>

typedef struct cgl_slider cgl_slider_t;

/**
 * Fired whenever the value changes **because of the user** (a drag, or
 * `cgl_slider_nudge()`). Never fired by `cgl_slider_set_value()` -- see the
 * note above.
 *
 * It is called **after** the value and the damage have been updated, so a
 * handler may read `cgl_slider_get_value()` and repaint other widgets.
 */
typedef void (*cgl_slider_cb_t)(cgl_slider_t *s, void *user);

typedef struct cgl_slider
{
    cgl_widget_t base; /**< <- must be first, see the CytGL manual, section 16.1 */

    cgl_color_t bg;    /**< fills the whole frame: this widget's background */
    cgl_color_t track; /**< the groove's unfilled part                     */
    cgl_color_t fill;  /**< the part the value has reached                 */
    cgl_color_t knob;  /**< the handle                                     */

    int32_t value;     /**< the shown value, always inside [vmin, vmax]     */
    int32_t vmin;      /**< low end of the range (0 by default)             */
    int32_t vmax;      /**< high end of the range (100 by default)          */

    cgl_slider_cb_t on_change;
    void *user;

    uint8_t orient;      /**< cgl_bar_orient_t                              */
    uint8_t reverse;     /**< 0 = the low end is at x0 / y1 (default)       */
    uint8_t track_w;     /**< groove thickness, across the travel axis       */
    uint8_t knob_thick;  /**< handle size along the travel axis             */
    uint8_t knob_long;   /**< handle size across the travel (0 = fill the frame) */
    uint8_t grabbed;     /**< 1 while a finger is dragging this slider       */
    uint8_t enabled;     /**< 0 = drawn dim and takes no input               */
} cgl_slider_t;

/* -------------------------------------------------------------------------- */
/* construction                                                               */
/* -------------------------------------------------------------------------- */

/**
 * Create a horizontal 0..100 slider at value 0, enabled, with
 * `track_w` 2 and a handle 6 thick that spans the frame.
 */
void cgl_slider_init(cgl_slider_t *s, const char *name, cgl_rect_t frame,
                     cgl_color_t bg, cgl_color_t track, cgl_color_t fill,
                     cgl_color_t knob);

/**
 * Set the range. `vmax <= vmin` is **rejected** (returns false, counts in
 * `cgl_slider_range_rejected()` and leaves the old range in place) rather than
 * silently turned into something arbitrary -- the same rule `cgl_bar_set_range()`
 * follows, and for the same reason: a slider whose range is secretly something
 * else shows a plausible wrong value, which is the hardest kind of bug to see.
 */
bool cgl_slider_set_range(cgl_slider_t *s, int32_t vmin, int32_t vmax);

/**
 * Set the value and repaint. **Does not fire `on_change`** (this is the caller's
 * own write). Clamped into the range; repaints only when the handle really moves.
 */
void cgl_slider_set_value(cgl_slider_t *s, int32_t value);

/** `percent` (0..100, clamped) of the range. Exact integer arithmetic. */
void cgl_slider_set_percent(cgl_slider_t *s, uint8_t percent);

int32_t cgl_slider_get_value(const cgl_slider_t *s);
uint8_t cgl_slider_get_percent(const cgl_slider_t *s);

/**
 * Move the value by `delta` as if the user had done it: clamps, repaints and
 * **fires `on_change`**. This is the door for a page whose board has one key
 * (see the note on keys in the header).
 *
 * @return true when the value actually changed (a nudge at either end of the
 *         range is a no-op and says so).
 */
bool cgl_slider_nudge(cgl_slider_t *s, int32_t delta);

/* -------------------------------------------------------------------------- */
/* appearance                                                                 */
/* -------------------------------------------------------------------------- */

/** Replace the four colours. Repaints only when one really changed. */
void cgl_slider_set_colors(cgl_slider_t *s, cgl_color_t bg, cgl_color_t track,
                           cgl_color_t fill, cgl_color_t knob);

/**
 * Groove thickness, handle thickness along the travel axis, and handle length
 * across it (`0` = span the frame).
 *
 * Every one of them is clamped **at draw time**, not here: a page may resize the
 * slider afterwards with `cgl_widget_set_frame()`, and a clamp remembered from
 * the old frame is a promise about a rectangle that no longer exists. The clamps
 * are: the groove's round caps never reach past the travel ends
 * (`track_w <= knob_thick`), and neither the handle nor the groove can be larger
 * than the frame.
 */
void cgl_slider_set_geometry(cgl_slider_t *s, uint8_t track_w, uint8_t knob_thick,
                             uint8_t knob_long);

/** Which screen axis the slider travels along. Repaints only when it changed. */
void cgl_slider_set_orient(cgl_slider_t *s, cgl_bar_orient_t orient);

/** `true` = the low end is at the far edge (right / top). Repaints when it changed. */
void cgl_slider_set_reverse(cgl_slider_t *s, bool reverse);

/** Install the change callback. `user` is handed back verbatim. */
void cgl_slider_set_on_change(cgl_slider_t *s, cgl_slider_cb_t cb, void *user);

/**
 * Dim the slider and make it ignore every event. A drag in flight is dropped
 * (the widget must not keep following a finger that started before it was
 * disabled -- the page's own decision to disable it is the newer information).
 */
void cgl_slider_set_enabled(cgl_slider_t *s, bool enabled);

bool cgl_slider_is_enabled(const cgl_slider_t *s);

/** True while a finger is dragging this slider. */
bool cgl_slider_is_grabbed(const cgl_slider_t *s);

/* -------------------------------------------------------------------------- */
/* observation                                                                */
/* -------------------------------------------------------------------------- */

/**
 * How many `cgl_slider_set_range()` calls were rejected because `vmax <= vmin`.
 *
 * Same pattern as `cgl_bar_range_rejected()` / `cgl_gradient_stops_dropped()`:
 * observable, so "my slider shows the wrong fraction" does not have to be
 * guessed. Under a normal configuration it is 0.
 *
 * WARNING: one counter for **all** sliders, like every other counter in the
 * framework -- it answers "did this ever happen", not "which one".
 */
uint32_t cgl_slider_range_rejected(void);

#endif /* CGL_SLIDER_H */
