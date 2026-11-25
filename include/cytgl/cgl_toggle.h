// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_toggle.h
  * @brief   LCD UI framework - animated on/off switch.
  *
  *  A toggle answers "is this on" -- and unlike a button, its whole value is
  *  that the answer is **visible at a glance without being read**. That is why
  *  the knob slides (the position says "which way") *and* the track changes
  *  colour (the colour says it from across the room), and why both are driven by
  *  the same `cgl_anim_t`: one tween, two interpolations, and the two can never
  *  disagree about how far through the flip we are.
  *
  *  Shape
  *  -----
  *  The widget's frame is the switch's **bounding box**, and it must be at least
  *  as wide as it is tall (a switch is a capsule):
  *
  *      frame
  *       +--------------------------------+
  *       |   (O                        )  |   capsule = the frame's track
  *       +--------------------------------+
  *          knob travels x0+d/2 .. x1-d/2   d = min(width, height)
  *
  *  `bg` fills the whole frame first, so the widget is self-clearing, and the
  *  four corner areas outside the capsule show it -- which means `bg` has to be
  *  the colour behind the switch, exactly like `cgl_button`'s `corner`.
  *
  *  Interaction
  *  -----------
  *      TOUCH_DOWN inside, released inside   flip
  *      TOUCH_DOWN inside, released outside  cancel (no flip)
  *      KEY_UP while focused                 flip
  *
  *  Both doors follow `cgl_button`: the release is what acts, so sliding off
  *  cancels, and the keyboard is only taken while `focused`, because the
  *  framework has no focus manager (see cgl_button.h) and only the page knows
  *  what its cursor is over.
  *
  *  There is deliberately **no pressed appearance**. A button needs one because
  *  nothing else happens until release; a switch's feedback is the flip itself,
  *  and a half-pressed switch would be an animation that means "maybe". Sliding
  *  off therefore cancels silently, which is the correct answer for "I changed my
  *  mind".
  *
  *  `on_change` fires when the state really flips
  *  ---------------------------------------------
  *  `cgl_toggle_set_on()` fires it too (a page that writes the switch is still
  *  telling the application the state changed) -- unlike `cgl_slider`, where the
  *  callback exists precisely to keep the page's own write from coming back. The
  *  difference is not an inconsistency: a switch and a slider are answering
  *  different questions, and "the state changed" is the same event whoever
  *  caused it.
  ******************************************************************************
  */
#ifndef CGL_TOGGLE_H
#define CGL_TOGGLE_H

#include <cytgl/cgl_widget.h>
#include <cytgl/cgl_anim.h>
#include <cytgl/cytgl_config.h>

typedef struct cgl_toggle cgl_toggle_t;

/**
 * Fired after the state has flipped (both states, and whether the user or the
 * page caused it). The animation has already been started when this runs, so a
 * handler may read `cgl_toggle_is_on()` and gets the new answer.
 */
typedef void (*cgl_toggle_cb_t)(cgl_toggle_t *t, void *user);

typedef struct cgl_toggle
{
    cgl_widget_t base; /**< <- must be first, see the CytGL manual, section 16.1 */

    cgl_anim_t anim;   /**< 0 = off, 256 = on: the knob's travel, and the blend */

    cgl_color_t bg;        /**< fills the whole frame: this widget's background */
    cgl_color_t off_track; /**< the capsule's colour when off                   */
    cgl_color_t on_track;  /**< the capsule's colour when on                    */
    cgl_color_t knob;      /**< the handle                                      */

    cgl_toggle_cb_t on_change;
    void *user;

    uint8_t on;      /**< the logical state; flips immediately, the pixels follow */
    uint8_t enabled; /**< 0 = drawn dim and takes no input                */
    uint8_t focused; /**< 1 = this toggle owns the keys                   */
    uint8_t grabbed; /**< 1 while a touch is down on it                   */
} cgl_toggle_t;

/* -------------------------------------------------------------------------- */
/* construction                                                               */
/* -------------------------------------------------------------------------- */

/** Create an "off" toggle, enabled, not focused, with a 2 px knob margin. */
void cgl_toggle_init(cgl_toggle_t *t, const char *name, cgl_rect_t frame,
                     cgl_color_t bg, cgl_color_t off_track, cgl_color_t on_track,
                     cgl_color_t knob);

/**
 * Set the state. `animate` slides the knob over `CGL_CFG_TOGGLE_MS`; `false`
 * snaps (what `on_create` wants, so a page never opens with its switches
 * animating from "off").
 *
 * Fires `on_change` only when the state really changed -- re-setting the state it
 * already has costs one comparison and no damage.
 */
void cgl_toggle_set_on(cgl_toggle_t *t, bool on, bool animate);

/** Flip the state, animating. Equivalent to `cgl_toggle_set_on(t, !on, true)`. */
void cgl_toggle_flip(cgl_toggle_t *t);

/** The logical state (flips at once; `cgl_toggle_is_animating()` says whether the pixels have caught up). */
bool cgl_toggle_is_on(const cgl_toggle_t *t);

/** True while the knob is still sliding. */
bool cgl_toggle_is_animating(const cgl_toggle_t *t);

/** What is drawn right now, 0..256 (0 = fully off, 256 = fully on). */
uint16_t cgl_toggle_shown_q8(const cgl_toggle_t *t);

/* -------------------------------------------------------------------------- */
/* appearance and state                                                       */
/* -------------------------------------------------------------------------- */

/** Replace the four colours. Repaints only when one really changed. */
void cgl_toggle_set_colors(cgl_toggle_t *t, cgl_color_t bg, cgl_color_t off_track,
                           cgl_color_t on_track, cgl_color_t knob);

/** Install the change callback. `user` is handed back verbatim. */
void cgl_toggle_set_on_change(cgl_toggle_t *t, cgl_toggle_cb_t cb, void *user);

/** Dim the toggle and make it ignore every event. A press in flight is dropped. */
void cgl_toggle_set_enabled(cgl_toggle_t *t, bool enabled);

bool cgl_toggle_is_enabled(const cgl_toggle_t *t);

/** Hand the keys to this toggle. Only a focused toggle consumes `CGL_EV_KEY_UP`. */
void cgl_toggle_set_focused(cgl_toggle_t *t, bool focused);

bool cgl_toggle_is_focused(const cgl_toggle_t *t);

#endif /* CGL_TOGGLE_H */
