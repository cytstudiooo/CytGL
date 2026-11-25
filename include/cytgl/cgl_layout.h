// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_layout.h
  * @brief   LCD UI framework - one-shot frame layout (stack + grid).
  *
  *  Every widget in this framework is positioned by an absolute `cgl_rect_t`
  *  and that is deliberate: a band renderer has no layout pass, it walks a
  *  tree of rectangles. What that costs is that *somebody* has to compute those
  *  rectangles, and until now that somebody was each page by hand -- the same
  *  "add the gap, keep a running y" arithmetic copied into every page that has
  *  more than two widgets on it.
  *
  *  This module is that arithmetic, in one place, and nothing else.
  *
  *  What it deliberately is not
  *  ---------------------------
  *  It is **not** a constraint solver and it is **not** a second geometry
  *  model. There is no `measure()` pass, no dirty propagation, no per-frame
  *  work: a layout function reads the box and the widgets' current sizes,
  *  writes frames with `cgl_widget_set_frame()` and returns. Nothing about
  *  drawing, events, culling or hit testing changes -- a widget cannot tell
  *  whether its frame was written by a page or by this module.
  *
  *  So the rule is the one in the manual: call it from `on_create()` (or from
  *  `on_frame()` in a page that re-layouts on entry), once. Calling it every
  *  frame would be both pointless and expensive, because
  *  `cgl_widget_set_frame()` marks damage for the old and the new rectangle.
  *
  *  Overflow is reported, never clipped silently
  *  --------------------------------------------
  *  A layout that does not fit is a bug in the page, and a layout engine that
  *  quietly squeezes it produces a UI that looks almost right on the panel it
  *  was written for and wrong on the next one. So nothing here scales to fit:
  *  an item that runs past the box is counted in `cgl_layout_overflow()` and
  *  drawn where the arithmetic puts it.
  *
  *  No heap, no recursion, no float
  *  -------------------------------
  *  The item lists are caller-owned arrays of pointers (usually a
  *  stack-allocated `cgl_widget_t *items[N]` inside `on_create()`), so there is
  *  no allocation anywhere in this module.
  ******************************************************************************
  */
#ifndef CGL_LAYOUT_H
#define CGL_LAYOUT_H

#include <cytgl/cgl_types.h>
#include <cytgl/cgl_widget.h>

/* --------------------------------------------------------------------------
 * Axes and alignment
 *
 * `cgl_layout_align_t` is deliberately **not** `cgl_align_t`: that one answers
 * "where does a line of text sit in its box" and its names are about the
 * writing direction (LEFT / RIGHT), while this one answers "where does a box
 * sit in a box" along either axis -- CGL_LAYOUT_START means the top edge on a
 * column layout just as much as it means the left edge on a row layout. Two
 * enums for two questions; the alternative is calling "top" LEFT.
 * ------------------------------------------------------------------------ */

typedef enum
{
    CGL_LAYOUT_ROW = 0, /**< main axis is x: children are placed left to right  */
    CGL_LAYOUT_COL = 1  /**< main axis is y: children are placed top to bottom  */
} cgl_layout_dir_t;

typedef enum
{
    CGL_LAYOUT_START = 0,  /**< near edge of the box (left / top)               */
    CGL_LAYOUT_CENTER = 1, /**< middle of the box                               */
    CGL_LAYOUT_END = 2     /**< far edge of the box (right / bottom)            */
} cgl_layout_align_t;

/* --------------------------------------------------------------------------
 * Stack: pack children along one axis
 * ------------------------------------------------------------------------ */

/**
 * Place `items` along `dir`, `gap` pixels apart, each keeping the **size it
 * already has** (the layout only decides *where*, never *how big*).
 *
 *   - main axis: packed from the box's near edge (box.x0 for ROW, box.y0 for
 *     COL) in array order;
 *   - cross axis: each item is placed by `align` inside the box, keeping its
 *     own cross size.
 *
 * A NULL entry is skipped without breaking the chain (a page can pass a slot
 * that is only filled on some builds).
 *
 * To have an item fill the cross axis, set its frame to the box's cross size
 * before calling -- that is the caller's decision, not something this module
 * guesses.
 */
void cgl_layout_stack(cgl_widget_t **items, uint8_t count, cgl_rect_t box,
                      cgl_layout_dir_t dir, int16_t gap, cgl_layout_align_t align);

/**
 * Like `cgl_layout_stack()`, but every item is **given** its size: the box
 * split into `count` equal slots along the main axis (`gap` between them) and
 * stretched to the full cross size.
 *
 * That is the shape a row of equal buttons or a column of equal menu entries
 * wants, and it is worth having as a separate call because "split a box into N
 * slots" is exactly the arithmetic a page would otherwise get slightly wrong:
 * the integer division, the leftover pixels, and the gap being counted once
 * too often.
 *
 * The leftover pixels of the division are spread one at a time over the first
 * slots (cumulative division), so no slot differs from another by more than one
 * pixel and the row still ends flush with the box's far edge -- the alternative
 * ("give the remainder to the last slot") makes the last button visibly wider
 * as soon as the box is not an exact multiple.
 *
 * There is no `align` parameter: an item that fills the cross axis has nothing
 * to align to.
 */
void cgl_layout_stack_equal(cgl_widget_t **items, uint8_t count, cgl_rect_t box,
                            cgl_layout_dir_t dir, int16_t gap);

/* --------------------------------------------------------------------------
 * Grid: fixed cells with optional spanning
 * ------------------------------------------------------------------------ */

/**
 * The rectangle of one grid cell (or of a block of `col_span` x `row_span`
 * cells), inside `box`.
 *
 * Cells are the box divided into `cols` x `rows` with `gap_x` / `gap_y`
 * between them; the leftover pixels of the division are left at the far edge,
 * and the result is clamped to `box` so a span can never run off it.
 *
 * `col_span` / `row_span` are what make this more than a tiling helper: a
 * header that spans all columns is
 *
 *     cgl_widget_set_frame(title, cgl_layout_cell(box, 2, 3, 4, 4, 0, 0, 2, 1));
 *
 * A degenerate grid (`cols == 0`, `rows == 0`, or gaps so wide that a cell
 * would have no pixels) returns `cgl_rect_none()` **and** counts the call in
 * `cgl_layout_rejected()`, so a page that hands over a box two pixels smaller
 * than its gaps gets a countable event and an empty rectangle rather than a
 * cell with a negative width.
 */
cgl_rect_t cgl_layout_cell(cgl_rect_t box, uint8_t cols, uint8_t rows,
                           int16_t gap_x, int16_t gap_y,
                           uint8_t col, uint8_t row,
                           uint8_t col_span, uint8_t row_span);

/**
 * Place `items` into the grid, row-major (item 0 at col 0 / row 0), one cell
 * each. Items beyond `cols * rows` are left untouched and counted in
 * `cgl_layout_rejected()` -- a page that grew a sixth entry in a 2x2 grid has
 * to be told, and "the button is not on screen" is the least informative way
 * to say it.
 *
 * For a spanning item use `cgl_layout_cell()` directly and
 * `cgl_widget_set_frame()`.
 */
void cgl_layout_grid(cgl_widget_t **items, uint8_t count, cgl_rect_t box,
                     uint8_t cols, uint8_t rows, int16_t gap_x, int16_t gap_y);

/* --------------------------------------------------------------------------
 * Observation
 * ------------------------------------------------------------------------ */

/**
 * How many items a layout call placed **outside** the box it was given (stack
 * packing that ran past the far edge).
 *
 * Same pattern as `cgl_widget_children_dropped()` / `cgl_bar_range_rejected()`:
 * observable, so "a widget of mine is half off the panel" does not have to be
 * found by eye on the target. Under a normal configuration it is 0.
 *
 * WARNING: the counter is cumulative and global (there is one instance of this
 * module). A page that re-layouts on every entry adds to it every time, which
 * is intended -- it is a "did this ever happen" instrument, not a per-frame
 * statistic.
 */
uint32_t cgl_layout_overflow(void);

/**
 * How many **calls** were rejected outright: a degenerate grid
 * (`cgl_layout_grid()` / `cgl_layout_cell()` with cols/rows = 0 or with gaps
 * wider than the box), or `cgl_layout_grid()` given more items than cells.
 *
 * Unlike `cgl_layout_overflow()` this counts calls, not items.
 */
uint32_t cgl_layout_rejected(void);

#endif /* CGL_LAYOUT_H */
