// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    app_page_showcase.h
  * @brief   Showcase submenu: the one row the main menu could not afford, and the
  *          place the three demonstration pages are launched from.
  *
  *  Why a submenu at all
  *  --------------------
  *  The main menu draws its rows by hand at a fixed pitch, and four rows of 8x16
  *  text is what a 172 px panel holds between the top bar and the readout line (five
  *  with the tighter geometry the split-flap build uses). Three more rows do not fit
  *  -- and rather than keep tightening a hand-computed layout until it collides with
  *  the footer, this page does what a menu of unknown length should always have done:
  *  it is a **`cgl_list`**, which scrolls, so the number of entries stops being a
  *  layout question.
  *
  *  It is also the page that demonstrates the two halves of the transition work,
  *  because a page change is the only thing here:
  *
  *    - entering a demo uses a **composed** transition -- a descriptor that says
  *      "slide from the right *and* blend through the background", which used to be
  *      an enum value that did not exist (see `cgl_page_trans_spec_t`);
  *    - and because that transition takes 260 ms, pressing BACK while it is still
  *      running **reverses it in flight** instead of being dropped: the page goes
  *      back out the way it came and you stay here.
  *
*  One key, and it is enough
*  -------------------------
*  A pushed page gets a short press, a long press (which the navigator pops the stack
 *  on) and -- 200 ms *after* that pop -- auto-repeat, i.e. never while this page is on
 *  top (the timeline is written out in app_page_gallery.h). So the whole page is:
 *
 *      tap        (KEY_UP, < 600 ms)  -> move the cursor one row (and wrap)
 *      double tap (KEY_DOUBLE)        -> open the entry the cursor is on
 *      hold                              -> leave, like every other page
 *      resume                             -> nothing; the cursor stays where it was put
 *
 *  **Why a double tap and not a long press.** A long press is the obvious choice for
 *  "open", and it is exactly what this page used to do -- but a port expresses "hold
 *  to leave" as `CGL_EV_KEY_LONG` **followed by** `CGL_EV_BACK` (see
 *  `port__poll_input()` in the board's cgl_port.c), and the navigator answers that
 *  BACK itself at `depth > 1`, **before** any page is asked. A page that opened on the
 *  `KEY_LONG` therefore had its own push silently discarded by the BACK belonging to
 *  the same gesture. Measured, before there was a way around it: this submenu pushed
 *  from the main menu, given exactly that pair, ended up back where it started
 *  (`tests/showcase_host_test.c` section B2).
 *
 *  The navigator used to carry a byte to fix that (`long_handled`: a page that
 *  consumed the `KEY_LONG` also owned the BACK behind it). **It no longer does** --
 *  `CGL_EV_KEY_DOUBLE` routes around the problem instead of patching it, because it
 *  arrives as **one** event with nothing behind it: no `CGL_EV_KEY_UP` in front of it
 *  (board_key.c *replaces* the second release, so a tap cannot fire twice) and no
 *  `CGL_EV_BACK` behind it (nothing for the navigator to reinterpret as "leave"). One
 *  event that means what it says, at any depth, with no navigator state at all.
 *
 *  The one consequence is the `tap_prev` byte in this struct: the UP in the middle of
 *  a double tap is a genuine tap and genuinely moves the cursor, so the entry to open
 *  is the one from *before* it. See `showcase__event()`.
 ******************************************************************************
 */
#ifndef APP_PAGE_SHOWCASE_H
#define APP_PAGE_SHOWCASE_H

#include <cytgl/cgl_types.h>
#include <cytgl/cgl_page.h>
#include <cytgl/cgl_panel.h>
#include <cytgl/cgl_label.h>
#include <cytgl/cgl_list.h>
#include <cytgl/cgl_screen.h>

#include "app_ctx.h"
#include "app_fx_config.h"

/**
 * One entry per demonstration page.
 *
 * **Derived from the switches, not written down.** The rule that keeps it in step
 * with app_page_showcase.c's two parallel tables (the names array and the target
 * switch) is enforced by the compiler rather than by discipline: the array is sized
 * `SHOWCASE_ITEMS[APP_SHOWCASE_ROWS]`, so leaving an entry out is a count mismatch,
 * not a silently missing row. A hand-written "3" next to a table that grows is a
 * number that is wrong in exactly the build nobody opens -- which is the same
 * argument the main menu's own row count is a ladder of `#if`s for.
 *
 * WARNING: this page is a `cgl_list` **because** the main menu's hand-computed row
 * pitch runs out at six rows (see the note on `MENU_ITEM_H` in app_page_menu.c, which
 * is explicit about this). That is why the image page is an entry *here* rather than
 * a seventh main-menu row: adding one there does not "need a little more room", it
 * needs a different widget, and this page already is one.
 */
#define APP_SHOWCASE_ROWS (3u + APP_FX_IMAGE)

typedef struct app_page_showcase
{
    cgl_page_t base; /**< <- must be the first member */

    cgl_screen_t *screen;
    app_links_t *links;

    cgl_panel_t root;
    cgl_panel_t top_bar;
    cgl_panel_t top_sep;

    cgl_label_t title;
    cgl_label_t hint;
    cgl_label_t footer;

    cgl_list_t list; /**< the entries; the list owns the scrolling, not this page */

    /**
     * The selected row as of the **last cursor move** -- one byte, and it exists
     * only because a double tap arrives as DOWN, UP, DOWN, DOUBLE: the UP in the
     * middle is a real tap and really moves the cursor, so when DOUBLE arrives the
     * row the user aimed at is one above where the cursor now is. See
     * `showcase__event()`.
     */
    uint8_t tap_prev;
} app_page_showcase_t;

/** Create the page (registration only; see `cgl_page_ctx_t` and app_ctx.h). */
void app_page_showcase_attach(cgl_page_t *page, const cgl_page_ctx_t *ctx);

#endif /* APP_PAGE_SHOWCASE_H */
