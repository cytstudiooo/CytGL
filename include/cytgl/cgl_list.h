// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_list.h
  * @brief   LCD UI framework - scrolling list with a cursor.
  *
  *  The last of the framework's input widgets, and the only one whose content is
  *  **not** part of the widget. Three decisions shape it, and each one is a place
  *  a list usually goes wrong on a device like this.
  *
  *  1. The items are a caller-owned array, not a buffer inside the widget
  *
  *  A `cgl_button_t` carries its own caption (`CGL_CFG_BUTTON_MAX_TEXT` bytes of
  *  RAM per button) because a button's text is a property of the button. A list's
  *  rows are not: a settings list is a constant table in flash, and a file list is
  *  built at run time. So the widget holds `const cgl_list_item_t *items` and a
  *  count -- 0 bytes of item storage per row, and a static `const` table costs
  *  nothing at all. The corollary is that **the array must outlive the list**, the
  *  same rule the gradient pointers in `cgl_button` follow.
  *
  *  2. It scrolls by whole rows
  *
  *  `first` is an item index, not a pixel offset. A pixel offset would need every
  *  row redrawn at a fractional position and every row's rect re-clipped, on a
  *  renderer whose band is 4 rows high -- and it would need a tween to avoid
  *  looking like a jump, which means a half-scrolled list is a state the page can
  *  observe. Whole-row scrolling is **exact**: after `first` changes, the list is
  *  drawn at a position that is a multiple of the row height, always. A drag still
  *  feels continuous because the finger's travel is accumulated in pixels
  *  (`scroll`) and only the quotient is applied, so one row of travel shows as one
  *  row of movement no matter how many small moves delivered it.
  *
  *  3. Keys are the page's business, touch is the widget's
  *
  *  The framework has no key codes. `cgl_event_t::key` is a raw index ("always 0 on
  *  a single-key board"), and what index 3 means is decided by the board port and
  *  the page -- which is exactly the position `cgl_button` takes when it says the
  *  page owns the `focused` flag because only the page knows what its cursor is
  *  over. Inventing `CGL_KEY_UP` here to make a list look self-contained would put
  *  a board's key map in the framework.
  *
  *  So the list handles **touch** and offers three functions the page calls from
  *  its own `on_event`: `cgl_list_move(l, +-1)` for up/down,
  *  `cgl_list_move_page(l, +-1)` for page-up/down, and `cgl_list_activate(l)` for
  *  OK. `focused` exists because of **appearance**, not because of input: a focused
  *  list draws its cursor as a solid bar and an unfocused one draws it dimmed, the
  *  way a desktop list greys its selection when the window is not active.
  *
  *  Touch: pick on release, unless the finger scrolled
  *  ------------------------------------------------
  *  A touch list has to answer "did the user pick this row or scroll the list",
  *  and a finger does both with the same gesture. The rule here is the button's
  *  rule plus one clause: the cursor follows the finger **down** (immediate
  *  feedback -- a list that only reacts on release feels broken), and the
  *  `on_select` callback fires on **release**, only if the finger stayed inside
  *  the row it went down in **and** the total vertical travel stayed under half a
  *  row. So a scroll never picks anything, and a tap that wandered by two pixels
  *  still does.
  *
  *  `on_select` is a **user** callback, the exact counterpart of `cgl_slider`'s
  *  `on_change` and `cgl_toggle`'s: `cgl_list_select()` does not fire it. A page
  *  that restores a remembered selection on entry must not have its own handler
  *  navigate somewhere as a side effect of restoring state, and that is a real bug
  *  the slider's tests were written to prevent.
  *
  *  Self-clearing and the scrollbar
  *  ------------------------------
  *  Like every widget, `draw` paints its whole frame first (the framework never
  *  clears a background for a widget -- a band renderer has nowhere to keep the
  *  previous frame). The scrollbar is reserved **inside** the frame's right edge
  *  and the rows are inset by it when it is shown, so the text never runs under
  *  it; a list too narrow for the bar plus one character hides the bar instead of
  *  overlapping the text.
  ******************************************************************************
  */
#ifndef CGL_LIST_H
#define CGL_LIST_H

#include <cytgl/cgl_widget.h>
#include <cytgl/cgl_font.h>
#include <cytgl/cgl_icon.h>
#include <cytgl/cytgl_config.h>

/** `selected` value meaning "no row is highlighted". */
#define CGL_LIST_NONE 0xFFFFu

/**
 * One row of `cgl_list`. **A table of these lives in flash** (write it
 * `static const`), which is the whole point of the caller-owned array: a list of
 * 40 settings costs its labels and a pointer.
 *
 * `icon` is drawn at scale 1, `CGL_ICON_MAX_SCALE`-independent of any `cgl_icon_t`
 * on the page: a list row's icon is a property of the row, and the row is not
 * three widgets. NULL means no icon and the text starts at the list's left inset.
 */
typedef struct
{
    const char *text;           /**< row label (never NULL; "" draws an empty row)   */
    const cgl_icon_mask_t *icon;/**< optional 1-bit glyph drawn at scale 1           */
} cgl_list_item_t;

typedef struct cgl_list cgl_list_t;

/**
 * Fired when the **user** picks a row -- on release over the row the touch went
 * down in, or from `cgl_list_activate()`.
 *
 * `user` is the pointer handed to `cgl_list_set_on_select()`. The row is read from
 * `cgl_list_selected()` inside the callback (it has already been updated).
 */
typedef void (*cgl_list_cb_t)(cgl_list_t *l, void *user);

struct cgl_list
{
    cgl_widget_t base; /**< <- must be first, see the CytGL manual, section 16.1 */

    const cgl_font_t *font;

    const cgl_list_item_t *items; /**< caller-owned; must outlive this list          */
    uint16_t count;               /**< rows in `items`                              */

    uint16_t selected; /**< the cursor, or CGL_LIST_NONE                     */
    uint16_t first;    /**< index of the top-most drawn row (whole-row scroll) */
    uint16_t drag_first; /**< `first` when the touch went down (drag anchor)  */

    cgl_color_t bg;     /**< row background (and the self-clearing fill)  */
    cgl_color_t fg;     /**< row text                                     */
    cgl_color_t bg_sel; /**< the cursor's row background                  */
    cgl_color_t fg_sel; /**< the cursor's row text                        */
    cgl_color_t bar;    /**< scrollbar thumb                              */

    cgl_list_cb_t on_select;
    void *user;

    int16_t drag_y; /**< y the touch went down at (drag anchor)         */
    int16_t scroll; /**< vertical finger travel since then, pixels      */

    uint8_t row_h; /**< row height in pixels (>= 1)                   */
    uint8_t gap;   /**< pixels between a row's icon and its text      */
    uint8_t focused;  /**< 1 = draw the cursor as active (the page sets it) */
    uint8_t disabled; /**< 1 = dimmed and takes no input at all             */
    uint8_t pressed;  /**< 1 while the finger is down inside the list       */
    uint8_t moved;    /**< 1 once the drag has passed half a row            */
};

/* -------------------------------------------------------------------------- */
/* construction                                                               */
/* -------------------------------------------------------------------------- */

/**
 * Create a list over an empty item set: `font` (NULL = `cgl_font_8x16`, the same
 * fallback `cgl_label_init()` and `cgl_button_init()` use), no cursor, `first` 0,
 * row height = `font->height + 4`, icon gap 4, enabled, unfocused.
 *
 * `bg` is also the self-clearing fill, so it has to be the colour behind the list.
 */
void cgl_list_init(cgl_list_t *l, const char *name, cgl_rect_t frame,
                   const cgl_font_t *font,
                   cgl_color_t bg, cgl_color_t fg,
                   cgl_color_t bg_sel, cgl_color_t fg_sel,
                   cgl_color_t bar);

/**
 * Replace the item array. `count == 0` (with a NULL array) empties the list.
 *
 * A NULL array with `count > 0` is **refused and counted**
 * (`cgl_list_rejected()`) -- the list keeps the array it had.
 *
 * The cursor and the scroll position are **clamped** to the new range rather than
 * reset: replacing a list's contents with a shorter one is what a "refresh" does,
 * and jumping the cursor to the top on every refresh is the defect this avoids.
 * The clamps are not refusals (nothing was asked for that cannot be done), and the
 * clamping is visible in `cgl_list_selected()` / `cgl_list_first_visible()`.
 */
void cgl_list_set_items(cgl_list_t *l, const cgl_list_item_t *items, uint16_t count);

/** Rows currently in the list. */
uint16_t cgl_list_count(const cgl_list_t *l);

/** Replace `bg` / `fg` / `bg_sel` / `fg_sel` / `bar`. Repaints only when one really changed. */
void cgl_list_set_colors(cgl_list_t *l, cgl_color_t bg, cgl_color_t fg,
                         cgl_color_t bg_sel, cgl_color_t fg_sel, cgl_color_t bar);

/**
 * Row height in pixels (clamped to 1..255). Repaints only when it changed.
 *
 * WARNING: `cgl_list_set_font()` recomputes the row height to `font->height + 4`
 * (the height that makes the default layout correct for that font), so a caller
 * that wants both must call this **after** the font. Last call wins; there is no
 * "the caller set it explicitly" flag to go stale.
 */
void cgl_list_set_row_height(cgl_list_t *l, uint8_t row_h);

/** Replace the font and adopt its natural row height (`height + 4`). Repaints only when the row height changed. */
void cgl_list_set_font(cgl_list_t *l, const cgl_font_t *font);

/** Gap between a row's icon and its text, pixels (clamped to 0..255). Repaints only when it changed. */
void cgl_list_set_icon_gap(cgl_list_t *l, uint8_t gap);

/* -------------------------------------------------------------------------- */
/* the cursor and the view                                                    */
/* -------------------------------------------------------------------------- */

/**
 * Move the cursor to `index` (or `CGL_LIST_NONE` to clear it) and scroll the view
 * so that it is visible. **Does not fire `on_select`** -- see the header.
 *
 * An index past the last row is refused (the cursor stays where it was) and
 * counted in `cgl_list_rejected()`. `CGL_LIST_NONE` is always legal.
 *
 * The view moves only as far as it has to: selecting a row that is already
 * visible does not scroll. That is the property that makes walking a list with
 * up/down feel right (the list is still until the cursor reaches the edge).
 */
void cgl_list_select(cgl_list_t *l, uint16_t index);

/** The cursor index, or `CGL_LIST_NONE`. */
uint16_t cgl_list_selected(const cgl_list_t *l);

/** Index of the top-most drawn row. */
uint16_t cgl_list_first_visible(const cgl_list_t *l);

/**
 * How many rows the frame can show, counting a partially visible last row. This is
 * the list's own arithmetic and the page needs it for "page down": it is
 * `ceil(height / row_h)`, and it is 0 for an empty frame.
 */
uint16_t cgl_list_visible_count(const cgl_list_t *l);

/**
 * Move the cursor by `delta` rows (`+1` = down) and keep it visible. Clamped at
 * both ends -- running off the end of a list is not an error, it is the end of the
 * list.
 *
 * A list with no cursor adopts one first (`first` when moving down, the last
 * visible row when moving up), so the very first press after a page opens lands on
 * a row rather than nowhere.
 */
void cgl_list_move(cgl_list_t *l, int delta);

/** Move the cursor by `pages` screens of rows (`cgl_list_visible_count()` each). */
void cgl_list_move_page(cgl_list_t *l, int pages);

/**
 * Scroll the view by `delta` rows without touching the cursor (clamped to the
 * scroll range). The page uses it for a scroll-only key; a touch drag does this
 * internally.
 */
void cgl_list_scroll(cgl_list_t *l, int delta);

/**
 * "The user pressed OK": fire `on_select` for the current cursor, if there is one.
 *
 * It always fires when there is a cursor -- unlike `cgl_list_select()`, which never
 * fires -- because this is the explicit "do it now" entry point and a caller that
 * invokes it has already decided that a user acted.
 */
void cgl_list_activate(cgl_list_t *l);

/* -------------------------------------------------------------------------- */
/* state                                                                      */
/* -------------------------------------------------------------------------- */

/** Install the pick callback. `user` is handed back verbatim. */
void cgl_list_set_on_select(cgl_list_t *l, cgl_list_cb_t cb, void *user);

/**
 * Whether this list's cursor is drawn as **active**. It has no effect on input
 * (touch does not care, and keys are the page's) -- it is the page's way of saying
 * "the cursor is over this list", the same responsibility the page has for
 * `cgl_button_set_focused()`.
 */
void cgl_list_set_focused(cgl_list_t *l, bool focused);

bool cgl_list_is_focused(const cgl_list_t *l);

/** Dim everything and make the list ignore touch. Repaints when it changed. */
void cgl_list_set_disabled(cgl_list_t *l, bool disabled);

bool cgl_list_is_disabled(const cgl_list_t *l);

/* -------------------------------------------------------------------------- */
/* observation                                                                */
/* -------------------------------------------------------------------------- */

/**
 * Cumulative refused requests: `cgl_list_select()` past the end, or
 * `cgl_list_set_items()` with a NULL array and a non-zero count. Normally 0.
 *
 * Same pattern as `cgl_button_clicks()` and `cgl_bar_range_rejected()`: on the
 * target "my list ignored me" is a finger press nobody can breakpoint, so it is a
 * number a host test can read instead. The **clamps** (the scroll range, and the
 * cursor after the items shrink) are deliberately not counted -- see
 * `cgl_list_set_items()`.
 */
uint32_t cgl_list_rejected(void);

#endif /* CGL_LIST_H */
