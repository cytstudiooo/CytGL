// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    app_page_gallery.h
  * @brief   Gallery page: the layout engine, the gradient / soft-edge / blur
  *          painters, and the five widgets added in this round -- on one screen.
  *
  *  What it is for
  *  --------------
  *  A framework can be tested to death and still have nobody able to answer "what
  *  does it look like". This page is that answer for one round's worth of work: it
  *  puts `cgl_layout`, `cgl_gradient`, `cgl_blur`, `cgl_icon`, `cgl_list`,
  *  `cgl_slider`, `cgl_toggle` and `cgl_button` on a 320x172 panel at once, laid
  *  out **by the layout engine** rather than by hand-computed rectangles -- so a
  *  regression in the layout arithmetic shows up as a picture that is visibly
  *  wrong, not only as an assertion nobody runs.
  *
  *  Why it is gated (and why the gate is a *page* switch)
  *  ----------------------------------------------------
  *  It is a demonstration, not a product: the H563 demo (2 MB flash, 640 KB RAM)
  *  builds it, the G431 demo (128 KB / 32 KB) leaves it out -- the same rule the
  *  split-flap clock follows (`APP_FX_SHOWCASE`, see app_fx_config.h).
  *
  *  One key, no touch panel -- and what the key's timeline really is
  *  ---------------------------------------------------------------
  *  These boards have **one key and no touch panel** (see board_key.h), so every page
  *  here has to work a whole interaction out of:
  *
  *      KEY_DOWN --(600 ms)--> KEY_LONG + CGL_EV_BACK --(200 ms)--> KEY_REPEAT ...
  *
  *  **The repeat comes *after* the long press, not before it.** The port turns the
  *  long press into the synthetic `CGL_EV_BACK` that means "leave this page", and the
  *  navigator pops the stack on it (see `cgl_page_nav_event()`), so a pushed page is
  *  gone at 600 ms while its first `KEY_REPEAT` -- the event "hold to scroll" needs --
  *  would only arrive at 800 ms. A page that is not the root of the stack therefore
  *  **cannot** use repeat at all, and an earlier version of this page that did looked
  *  like it worked while the cursor could never move on the board.
  *
  *  What is left is one event, and it has to carry the page:
  *
  *    - a **tap** (`KEY_UP`, released before 600 ms) **moves the list cursor** one
  *      row and wraps, which repaints the card's painter, the slider and the status
  *      line -- and it is deliberately **not consumed**, so the same tap reaches the
  *      framework's own key path where the focused **button** really is pressed and
  *      its `on_click` fires (that callback flips the **toggle**, whose tween then
  *      runs). One press, one page, and every control on it reacts -- which is the
  *      honest way to show five widgets driven by a single key;
  *    - **holding** is the navigator's: BACK, i.e. leave.
  ******************************************************************************
  */
#ifndef APP_PAGE_GALLERY_H
#define APP_PAGE_GALLERY_H

#include <cytgl/cgl_types.h>
#include <cytgl/cgl_page.h>
#include <cytgl/cgl_panel.h>
#include <cytgl/cgl_label.h>
#include <cytgl/cgl_layout.h>
#include <cytgl/cgl_list.h>
#include <cytgl/cgl_button.h>
#include <cytgl/cgl_slider.h>
#include <cytgl/cgl_toggle.h>
#include <cytgl/cgl_icon.h>
#include <cytgl/cgl_blur.h>
#include <cytgl/cgl_gradient.h>
#include <cytgl/cgl_anim.h>
#include <cytgl/cgl_screen.h>

#include "app_ctx.h"
#include "app_fx_config.h"

/** Rows in the gallery list. Also the number of card modes the slider maps onto. */
#define APP_GALLERY_ROWS 6

/**
 * A tiny widget that owns **no state beyond a mode number** and paints one of the
 * painters this round added.
 *
 * Why it lives in the *page* and not in the framework: it is not a control -- no
 * API, no interaction, nothing worth publishing -- it is the page's way of getting
 * `cgl_canvas_*` calls into the widget tree, which is the only way anything gets
 * drawn in a band renderer. Writing it here, with its four call sites visible
 * together, is the honest shape for a demonstration.
 */
typedef struct
{
    cgl_widget_t base;   /**< <- must be first (the widget recipe, manual 16.1) */
    cgl_gradient_t ramp; /**< the 4-stop ramp the first three modes paint      */
    uint8_t mode;        /**< 0..3, see gallery__paint()                       */
} app_gallery_paint_t;

typedef struct app_page_gallery
{
    cgl_page_t base; /**< <- must be the first member */

    cgl_screen_t *screen;
    app_links_t *links;

    cgl_panel_t root;
    cgl_panel_t top_bar;
    cgl_panel_t top_sep;

    cgl_label_t title;
    cgl_label_t status; /**< "ROW n/6" -- the cursor, where the readouts go on this panel */

    cgl_list_t list;

    cgl_shadow_t card_shadow; /**< inserted **before** the card: draw order is insertion order */
    app_gallery_paint_t card; /**< the painter demonstration                                 */
    cgl_slider_t slider;      /**< follows the cursor: the value->pixel mapping, on screen    */
    cgl_toggle_t toggle;
    cgl_icon_t icons[3];      /**< two enabled, one disabled (the dimmed reference)          */
    cgl_button_t button;

    uint16_t shown; /**< last row published, so the status label is only rewritten on change */
} app_page_gallery_t;

/** Create the page (registration only; see `cgl_page_ctx_t` and app_ctx.h). */
void app_page_gallery_attach(cgl_page_t *page, const cgl_page_ctx_t *ctx);

#endif /* APP_PAGE_GALLERY_H */
