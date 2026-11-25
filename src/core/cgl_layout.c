// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_layout.c
  * @brief   LCD UI framework - one-shot frame layout (stack + grid).
  *
  *  See cgl_layout.h for what this module is and is not. The one thing worth
  *  restating here is the direction of the dependency: this file calls
  *  `cgl_widget_set_frame()` and nothing else in the framework calls back into
  *  it. A page that never includes cgl_layout.h pays nothing, and a widget
  *  cannot tell that a layout engine exists.
  *
  *  Why `cgl_widget_set_frame()` and not writing `w->frame` directly
  *  -----------------------------------------------------------------
  *  Because the setter is the thing that marks the old *and* the new rectangle
  *  damaged. A layout that moved a widget by writing the field would leave the
  *  pixels at the old place on screen until something else happened to
  *  repaint them -- and the band pipeline has no previous frame to notice.
  *  It costs two damage rectangles per item, which is why these functions are
  *  documented as "call once from on_create()", not per frame.
  ******************************************************************************
  */
#include <cytgl/cgl_layout.h>

/* -------------------------------------------------------------------------- */
/* counters (observable, same pattern as the widget / bar counters)           */
/* -------------------------------------------------------------------------- */

static uint32_t s_overflow = 0u;
static uint32_t s_rejected = 0u;

uint32_t cgl_layout_overflow(void)
{
    return s_overflow;
}

uint32_t cgl_layout_rejected(void)
{
    return s_rejected;
}

/* -------------------------------------------------------------------------- */
/* geometry helpers                                                           */
/* -------------------------------------------------------------------------- */

/** Cross-axis placement of a segment of size `size` inside [c0, c1]. */
static int16_t layout__place(int16_t c0, int16_t c1, int16_t size, cgl_layout_align_t align)
{
    int16_t room = (int16_t)(c1 - c0 + 1 - size);

    if (room < 0)
    {
        room = 0;
    }
    switch (align)
    {
    case CGL_LAYOUT_CENTER:
        return (int16_t)(c0 + (room / 2));
    case CGL_LAYOUT_END:
        return (int16_t)(c0 + room);
    case CGL_LAYOUT_START:
    default:
        return c0;
    }
}

/** Build a frame out of a position and a size on the two axes, in the right order. */
static cgl_rect_t layout__frame(cgl_layout_dir_t dir, int16_t main0, int16_t main_size,
                                int16_t cross0, int16_t cross_size)
{
    if (dir == CGL_LAYOUT_ROW)
    {
        return cgl_rect_wh(main0, cross0, main_size, cross_size);
    }
    return cgl_rect_wh(cross0, main0, cross_size, main_size);
}

/* -------------------------------------------------------------------------- */
/* stack                                                                      */
/* -------------------------------------------------------------------------- */

void cgl_layout_stack(cgl_widget_t **items, uint8_t count, cgl_rect_t box,
                      cgl_layout_dir_t dir, int16_t gap, cgl_layout_align_t align)
{
    int16_t cursor;
    int16_t main_end;
    int16_t cross0;
    int16_t cross1;
    uint8_t i;

    if ((items == NULL) || (count == 0u) || cgl_rect_is_empty(box))
    {
        return;
    }

    if (dir == CGL_LAYOUT_ROW)
    {
        cursor = box.x0;
        main_end = box.x1;
        cross0 = box.y0;
        cross1 = box.y1;
    }
    else
    {
        cursor = box.y0;
        main_end = box.y1;
        cross0 = box.x0;
        cross1 = box.x1;
    }

    for (i = 0u; i < count; i++)
    {
        cgl_widget_t *w = items[i];
        cgl_rect_t f;
        int16_t main_size;
        int16_t cross_size;

        if (w == NULL)
        {
            continue; /* a hole in the list is not an error, it is just absent */
        }
        f = w->frame;
        if (dir == CGL_LAYOUT_ROW)
        {
            main_size = cgl_rect_width(f);
            cross_size = cgl_rect_height(f);
        }
        else
        {
            main_size = cgl_rect_height(f);
            cross_size = cgl_rect_width(f);
        }
        if ((main_size <= 0) || (cross_size <= 0))
        {
            /* An empty widget has nothing to place; moving it would only mark
               two damage rectangles for pixels that do not exist. */
            continue;
        }

        cgl_widget_set_frame(w, layout__frame(dir, cursor, main_size,
                                              layout__place(cross0, cross1, cross_size, align),
                                              cross_size));

        if ((int16_t)(cursor + main_size - 1) > main_end)
        {
            /* The far edge of this item is outside the box. Counted per item,
               including for the last one: an item that ends past the far edge
               is overflow whether or not something follows it. */
            s_overflow++;
        }
        cursor = (int16_t)(cursor + main_size + gap);
    }
}

void cgl_layout_stack_equal(cgl_widget_t **items, uint8_t count, cgl_rect_t box,
                            cgl_layout_dir_t dir, int16_t gap)
{
    int16_t cursor;
    int16_t main_start;
    int16_t cross0;
    int16_t cross1;
    int16_t avail;
    int32_t prev;
    uint8_t i;

    if ((items == NULL) || (count == 0u) || cgl_rect_is_empty(box))
    {
        return;
    }

    if (dir == CGL_LAYOUT_ROW)
    {
        main_start = box.x0;
        cross0 = box.y0;
        cross1 = box.y1;
        avail = (int16_t)(cgl_rect_width(box) - ((int16_t)(count - 1u) * gap));
    }
    else
    {
        main_start = box.y0;
        cross0 = box.x0;
        cross1 = box.x1;
        avail = (int16_t)(cgl_rect_height(box) - ((int16_t)(count - 1u) * gap));
    }

    if (avail < (int16_t)count)
    {
        /* Not enough room for `count` one-pixel slots: the only thing a
           division could produce here is a zero-width widget, which every
           rasteriser in the framework treats as "draw nothing" -- a layout
           that silently produced invisible widgets is worse than one that
           says no. */
        s_rejected++;
        return;
    }

    cursor = main_start;
    prev = 0;
    for (i = 0u; i < count; i++)
    {
        cgl_widget_t *w = items[i];
        /* Cumulative division: slot i runs from `avail*i/count` to
           `avail*(i+1)/count`, which spreads the leftover pixels one at a time
           over the first slots instead of dumping them all on the last one. */
        int32_t end = ((int32_t)avail * (int32_t)(i + 1u)) / (int32_t)count;
        int16_t size = (int16_t)(end - prev);

        prev = end;
        if (w == NULL)
        {
            cursor = (int16_t)(cursor + size + gap);
            continue;
        }
        cgl_widget_set_frame(w, layout__frame(dir, cursor, size,
                                              cross0, (int16_t)(cross1 - cross0 + 1)));
        cursor = (int16_t)(cursor + size + gap);
    }
}

/* -------------------------------------------------------------------------- */
/* grid                                                                       */
/* -------------------------------------------------------------------------- */

cgl_rect_t cgl_layout_cell(cgl_rect_t box, uint8_t cols, uint8_t rows,
                           int16_t gap_x, int16_t gap_y,
                           uint8_t col, uint8_t row,
                           uint8_t col_span, uint8_t row_span)
{
    int16_t cw;
    int16_t ch;
    int16_t x0;
    int16_t y0;
    int16_t x1;
    int16_t y1;

    if ((cols == 0u) || (rows == 0u) || cgl_rect_is_empty(box))
    {
        s_rejected++;
        return cgl_rect_none();
    }
    if ((col_span == 0u) || (row_span == 0u))
    {
        s_rejected++;
        return cgl_rect_none();
    }

    cw = (int16_t)((cgl_rect_width(box) - ((int16_t)(cols - 1u) * gap_x)) / (int16_t)cols);
    ch = (int16_t)((cgl_rect_height(box) - ((int16_t)(rows - 1u) * gap_y)) / (int16_t)rows);
    if ((cw <= 0) || (ch <= 0))
    {
        /* The gaps ate the box. Reported rather than clamped to 1: a 1 px cell
           would draw a 1 px widget, which reads on the panel as "the layout
           engine is broken" rather than "my gaps are too wide". */
        s_rejected++;
        return cgl_rect_none();
    }

    x0 = (int16_t)(box.x0 + ((int16_t)col * (int16_t)(cw + gap_x)));
    y0 = (int16_t)(box.y0 + ((int16_t)row * (int16_t)(ch + gap_y)));
    x1 = (int16_t)(x0 + ((int16_t)col_span * cw) + ((int16_t)(col_span - 1u) * gap_x) - 1);
    y1 = (int16_t)(y0 + ((int16_t)row_span * ch) + ((int16_t)(row_span - 1u) * gap_y) - 1);

    if (x1 > box.x1)
    {
        x1 = box.x1;
    }
    if (y1 > box.y1)
    {
        y1 = box.y1;
    }
    return cgl_rect(x0, y0, x1, y1);
}

void cgl_layout_grid(cgl_widget_t **items, uint8_t count, cgl_rect_t box,
                     uint8_t cols, uint8_t rows, int16_t gap_x, int16_t gap_y)
{
    uint8_t i;

    if ((items == NULL) || (count == 0u))
    {
        return;
    }
    /* The product is compared in `int` and not `uint8_t`: 16 x 16 cells is
       256, which wraps to 0 in a byte and would turn a legitimate grid into a
       rejection. */
    if ((cols == 0u) || (rows == 0u) || ((int)count > ((int)cols * (int)rows)))
    {
        /* More items than cells: placing the first ones and dropping the rest
           would put a page into a state where half of its buttons exist, so
           the whole call is refused and the page keeps the frames it had. */
        s_rejected++;
        return;
    }

    for (i = 0u; i < count; i++)
    {
        cgl_rect_t cell = cgl_layout_cell(box, cols, rows, gap_x, gap_y,
                                          (uint8_t)(i % cols), (uint8_t)(i / cols), 1u, 1u);

        if (cgl_rect_is_empty(cell))
        {
            return; /* the cell call already counted the rejection */
        }
        if (items[i] != NULL)
        {
            cgl_widget_set_frame(items[i], cell);
        }
    }
}
