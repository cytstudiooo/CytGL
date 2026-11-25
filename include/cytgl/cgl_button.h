// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_button.h
  * @brief   LCD UI framework - push button widget.
  *
  *  A button answers one question -- "was this thing actuated" -- and it is the
  *  first built-in widget in the framework that **takes input**. It follows the
  *  recipe the manual gives for every widget (section 16.1):
  *
  *      - the struct starts with `cgl_widget_t base`;
  *      - one vtable, written with designated initialisers;
  *      - `draw` fills its **whole frame** (the framework never clears a
  *        background for a widget -- a band renderer has nowhere to keep the
  *        previous frame);
  *      - a setter marks damage only when the drawn pixels can really change.
  *
  *  Three states, and only three
  *  ----------------------------
  *      released   `bg`      / `grad`
  *      pressed    `bg_press`/ `grad_press`
  *      disabled   `bg` faded half way into `corner`, `fg` faded into that
  *
  *  `pressed` is the widget's own state, not a transient: a button stays
  *  pressed while the finger is down and until the matching release arrives, so
  *  "slide off the button and let go" cancels the click instead of firing it.
  *
  *  Note that `disabled` is derived and not configurable. The obvious
  *  alternative -- two more colour fields -- is what makes a disabled state
  *  silently identical to the enabled one on the day the page forgets to set
  *  them, and the fade direction (`corner`, i.e. the page behind the button) is
  *  the one thing that is always meaningful.
  *
  *  Input: the two doors, and who decides
  *  -------------------------------------
  *  The framework has **no focus manager** (there is no keyboard, no tab order
  *  and no single "current widget" in a page that may hold a dial, a list and
  *  three buttons at once), so the button takes input from two places and lets
  *  the page choose which one is live:
  *
  *      - **touch** (`CGL_EV_TOUCH_DOWN/MOVE/UP`) is hit tested against the
  *        button's frame, translated by the subtree offset. Itself-contained: a
  *        page with a touch panel needs nothing else.
  *      - **keys** (`CGL_EV_KEY_DOWN/UP`) are only taken while `focused` is
  *        true. The page moves that flag between its buttons -- that is the
  *        "cursor" on a board with one encoder, and it is the page's business
  *        because only the page knows what its cursor is over.
  *
  *  Both doors return true ("consumed") only when they really did something
  *  with the event, so `cgl_widget_dispatch_event()` keeps walking otherwise.
  *
  *  Rounded corners and the self-clearing rule
  *  ------------------------------------------
  *  A rounded rectangle does not cover its own frame, and the framework gives a
  *  widget no background to show through. So `radius > 0` paints the four
  *  corner areas with `corner` (CGL_CFG_BG_COLOR by default) -- the widget is
  *  still self-clearing, but the caller has to say what is behind it with
  *  `cgl_button_set_radius()`. `radius == 0` (the default) is a plain
  *  rectangle and needs no corner colour at all.
  *
  *  Like `cgl_bar`, `border_w` doubles as the padding: the caption is laid out
  *  inside the frame inset by `border_w`. There is no second inset knob,
  *  because the two would always be set to the same number.
  *
  *  Gradients are pointers, not copies
  *  ----------------------------------
  *  `grad` / `grad_press` point at caller-owned descriptors (normally a
  *  `static const cgl_gradient_t`), which is what keeps a button small in RAM
  *  and lets ten buttons share one ramp. The button never copies and never
  *  frees them, so their lifetime has to cover the button's.
  ******************************************************************************
  */
#ifndef CGL_BUTTON_H
#define CGL_BUTTON_H

#include <cytgl/cgl_widget.h>
#include <cytgl/cgl_font.h>
#include <cytgl/cgl_gradient.h>
#include <cytgl/cytgl_config.h>
/* cgl_align_t (CGL_ALIGN_LEFT / CENTER / RIGHT) -- for the caption's placement
   inside the button. It is declared in cgl_label.h because a label was the
   first widget to need it, and there is deliberately only one such enum in the
   framework: a button caption and a label line are the same question. */
#include <cytgl/cgl_label.h>

typedef struct cgl_button cgl_button_t;

/**
 * Fired on **release while pressed** -- not on press, so that sliding off the
 * button and letting go outside it cancels the click.
 *
 * `user` is the pointer handed to `cgl_button_set_on_click()`.
 */
typedef void (*cgl_button_cb_t)(cgl_button_t *b, void *user);

typedef struct cgl_button
{
    cgl_widget_t base;   /**< <- must be first, see the CytGL manual, section 16.1 */

    const cgl_font_t *font;

    cgl_color_t bg;         /**< released fill (used when `grad` is NULL)      */
    cgl_color_t bg_press;   /**< pressed fill (used when `grad_press` is NULL) */
    cgl_color_t fg;         /**< caption colour                                */
    cgl_color_t border;     /**< ring colour                                    */
    /**
     * What is **behind** the button: the page background.
     *
     * It is used for two things, and both are why it is a field rather than a
     * constant: `radius > 0` paints it into the four corner areas (so the
     * widget still covers its whole frame -- see the note above), and the
     * `disabled` state fades towards it.
     *
     * Default is CGL_CFG_BG_COLOR. A button on a panel of another colour has
     * to say so, or its rounded corners will show a rectangle of page colour.
     */
    cgl_color_t corner;

    const cgl_gradient_t *grad;       /**< NULL / < 2 stops = use `bg`         */
    const cgl_gradient_t *grad_press; /**< NULL / < 2 stops = use `bg_press`   */

    cgl_button_cb_t on_click;
    void *user;

    char text[CGL_CFG_BUTTON_MAX_TEXT];

    uint8_t align;       /**< cgl_align_t: where the caption sits in the box   */
    uint8_t border_w;    /**< ring thickness in pixels; also the caption inset  */
    uint8_t radius;      /**< corner radius in pixels, 0 = square               */
    uint8_t press_shift; /**< caption offset while pressed, pixels (default 1)  */
    uint8_t pressed;     /**< 1 while the button is held down                   */
    uint8_t focused;     /**< 1 = this button owns the keys                     */
    uint8_t disabled;    /**< 1 = drawn dimmed and takes no input at all        */
} cgl_button_t;

/* -------------------------------------------------------------------------- */
/* construction                                                               */
/* -------------------------------------------------------------------------- */

/**
 * Create a square button: `bg` released, `bg_press` pressed (defaults to a
 * dimmed `bg` when the caller passes the same colour twice -- pass a real
 * second colour to control it), `fg` caption, no border, no gradient, enabled,
 * not focused, `press_shift` 1.
 *
 * `font == NULL` means `cgl_font_8x16`, the same fallback `cgl_label_init()`
 * uses.
 */
void cgl_button_init(cgl_button_t *b, const char *name, cgl_rect_t frame,
                     const char *text, const cgl_font_t *font,
                     cgl_color_t bg, cgl_color_t bg_press, cgl_color_t fg);

/** Replace the caption. Repaints only when the content really changed. */
void cgl_button_set_text(cgl_button_t *b, const char *text);

/** The current caption (never NULL). */
const char *cgl_button_get_text(const cgl_button_t *b);

/* -------------------------------------------------------------------------- */
/* appearance                                                                 */
/* -------------------------------------------------------------------------- */

/** Replace `bg` / `bg_press` / `fg`. Repaints only when one really changed. */
void cgl_button_set_colors(cgl_button_t *b, cgl_color_t bg, cgl_color_t bg_press,
                           cgl_color_t fg);

/**
 * Draw a `width` pixel ring in `color`; `width == 0` (the default) removes it.
 * The ring is also the caption inset.
 *
 * Clamped so that at least one pixel line of button stays between the two
 * sides, so a button thinner than 3 px gets no ring -- the same promise
 * `cgl_bar_set_border()` makes.
 */
void cgl_button_set_border(cgl_button_t *b, cgl_color_t color, uint8_t width);

/**
 * Round the corners to `radius` pixels and paint the four corner areas (the
 * part of the frame outside the silhouette) with `corner` -- which is also the
 * colour the `disabled` state fades towards, so it has to be the page
 * background either way.
 *
 * `radius == 0` means square, which is the default and the only shape that
 * needs no corner colour. `radius == 1` is treated as square too: a one pixel
 * radius would cut a single pixel off each corner, which reads as noise.
 */
void cgl_button_set_radius(cgl_button_t *b, uint8_t radius, cgl_color_t corner);

/** Attach/detach the released-state ramp (NULL = back to the flat `bg`). */
void cgl_button_set_gradient(cgl_button_t *b, const cgl_gradient_t *g);

/** Attach/detach the pressed-state ramp (NULL = back to the flat `bg_press`). */
void cgl_button_set_gradient_pressed(cgl_button_t *b, const cgl_gradient_t *g);

/** Where the caption sits inside the box (cgl_align_t). */
void cgl_button_set_align(cgl_button_t *b, cgl_align_t align);

/** How far the caption moves while pressed (default 1). 0 disables the shift. */
void cgl_button_set_press_shift(cgl_button_t *b, uint8_t pixels);

/* -------------------------------------------------------------------------- */
/* state                                                                      */
/* -------------------------------------------------------------------------- */

/** Install the release callback. `user` is handed back verbatim. */
void cgl_button_set_on_click(cgl_button_t *b, cgl_button_cb_t cb, void *user);

/**
 * Drive the pressed state by hand (a page that reads a GPIO key matrix, or a
 * test). It does **not** fire `on_click` -- the callback belongs to a real
 * release, and a synthetic press has no release to pair with.
 */
void cgl_button_set_pressed(cgl_button_t *b, bool pressed);

bool cgl_button_is_pressed(const cgl_button_t *b);

/**
 * Hand the keys to this button. Only a focused button consumes
 * `CGL_EV_KEY_DOWN` / `CGL_EV_KEY_UP`; touch input does not care.
 */
void cgl_button_set_focused(cgl_button_t *b, bool focused);

bool cgl_button_is_focused(const cgl_button_t *b);

/** Dim the button and make it ignore every event. Repaints when it changed. */
void cgl_button_set_disabled(cgl_button_t *b, bool disabled);

bool cgl_button_is_disabled(const cgl_button_t *b);

/* -------------------------------------------------------------------------- */
/* observation                                                                */
/* -------------------------------------------------------------------------- */

/**
 * How many clicks this button has fired in total (the number of times
 * `on_click` was called, whether or not a callback is installed).
 *
 * Same pattern as `cgl_widget_children_dropped()` / `cgl_layout_overflow()`:
 * it turns "did my button fire" -- which on the target is a finger press you
 * cannot set a breakpoint on -- into a number a host test can read.
 */
uint32_t cgl_button_clicks(void);

#endif /* CGL_BUTTON_H */
