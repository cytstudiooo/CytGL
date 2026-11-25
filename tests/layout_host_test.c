// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    layout_host_test.c
  * @brief   Spec of the one-shot layout engine (src/core/cgl_layout.c).
  *
  *  Layout is arithmetic that every page used to write by hand, which makes it
  *  the classic place for "it is one pixel off and only on the row that wraps".
  *  A screenshot cannot settle any of the things below, so they are measured:
  *
  *   1. **Packing**: gap counted between items and not after the last one, and
  *      the caller's sizes preserved -- the layout decides *where*, never *how
  *      big*.
  *   2. **Cross-axis alignment** in all three positions and on both axes,
  *      because "END" means the bottom edge on a column and the right edge on
  *      a row and that is the mapping people invert.
  *   3. **Equal splitting** ends flush with the box and never differs by more
  *      than one pixel between slots -- the two properties the naive
  *      "width / n, remainder to the last one" gets one of.
  *   4. **Grid** cells and **spans**: a cell that covers two columns is two
  *      cells plus the gap between them, and never runs outside the box.
  *   5. **Overflow and rejection are counted, not silently absorbed**: stacking
  *      past the box, a grid with more items than cells, and a grid whose gaps
  *      are wider than the box.
  *   6. **It really is one-shot**: the widget's own draw and event model is
  *      untouched -- the frames are set and then the ordinary tree walker
  *      paints them, which the picture at the end shows.
  *
  *  The last step renders the results (plain cgl_panel widgets whose frames the
  *  layout wrote) into build/layout_test.ppm/.bmp.
  *
  *  Build & run
  *  -----------
  *      cmake -B build/host -DCYTGL_BUILD_TESTS=ON
  *      cmake --build build/host
  *      ctest --test-dir build/host -R layout_test --output-on-failure
  ******************************************************************************
  */
#include <stdio.h>

#include <cytgl/cgl_layout.h>
#include <cytgl/cgl_panel.h>
#include <cytgl/cytgl_config.h>
#include "test_image_out.h"

#define FB_W CGL_CFG_SCREEN_W
#define FB_H CGL_CFG_SCREEN_H

#define PX(x, y) s_fb[((int32_t)(y) * (int32_t)FB_W) + (int32_t)(x)]

#define C_OUT CGL_RGB565(0, 255, 0)
#define C1 CGL_RGB565(64, 96, 200)
#define C2 CGL_RGB565(200, 96, 64)
#define C3 CGL_RGB565(96, 200, 96)

static cgl_color_t s_fb[FB_W * FB_H];
static cgl_canvas_t s_canvas;
static cgl_panel_t s_root;

static int s_fails = 0;

#define CHECK(cond, ...)                                \
    do                                                  \
    {                                                   \
        if (!(cond))                                    \
        {                                               \
            s_fails++;                                  \
            printf("  FAIL: ");                         \
            printf(__VA_ARGS__);                        \
            printf("   [%s:%d]\n", __FILE__, __LINE__); \
        }                                               \
    } while (0)

/* -------------------------------------------------------------------------- */
/* harness                                                                    */
/* -------------------------------------------------------------------------- */

static void scene_begin(void)
{
    int32_t i;

    for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
    {
        s_fb[i] = C_OUT;
    }
}

static void render(void)
{
    cgl_canvas_init(&s_canvas, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);
    cgl_widget_draw_tree(&s_root.base, &s_canvas);
}

/** The frames the layout produced, as "x0,y0 w x h". */
static void dump(const char *what, cgl_widget_t **items, uint8_t n)
{
    uint8_t i;

    printf("  %s:", what);
    for (i = 0u; i < n; i++)
    {
        printf(" (%d,%d %dx%d)", (int)items[i]->frame.x0, (int)items[i]->frame.y0,
               (int)cgl_rect_width(items[i]->frame), (int)cgl_rect_height(items[i]->frame));
    }
    printf("\n");
}

/* -------------------------------------------------------------------------- */
/* 1. packing                                                                 */
/* -------------------------------------------------------------------------- */

static void test_stack_row(void)
{
    static cgl_panel_t p[3];
    cgl_widget_t *items[3];
    cgl_rect_t box = cgl_rect_wh(10, 10, 200, 40);
    uint8_t i;

    /* 40, 60 and 30 wide, all 20 tall: the sizes are the caller's. */
    cgl_panel_init(&p[0], "a", cgl_rect_wh(0, 0, 40, 20), C1, C1);
    cgl_panel_init(&p[1], "b", cgl_rect_wh(0, 0, 60, 20), C2, C2);
    cgl_panel_init(&p[2], "c", cgl_rect_wh(0, 0, 30, 20), C3, C3);
    for (i = 0u; i < 3u; i++)
    {
        items[i] = &p[i].base;
    }

    cgl_layout_stack(items, 3u, box, CGL_LAYOUT_ROW, 5, CGL_LAYOUT_START);
    dump("row/start", items, 3u);

    CHECK(p[0].base.frame.x0 == 10, "item 0 starts at the box edge (got %d)", (int)p[0].base.frame.x0);
    CHECK(p[1].base.frame.x0 == 55, "item 1 follows item 0 plus one gap (got %d)", (int)p[1].base.frame.x0);
    CHECK(p[2].base.frame.x0 == 120, "item 2 follows item 1 plus one gap (got %d)", (int)p[2].base.frame.x0);
    CHECK(cgl_rect_width(p[0].base.frame) == 40, "the layout must not resize an item");
    CHECK(cgl_rect_height(p[0].base.frame) == 20, "the layout must not resize an item");
    CHECK(p[0].base.frame.y0 == 10, "START on a row is the top edge (got %d)", (int)p[0].base.frame.y0);
    CHECK(cgl_layout_overflow() == 0u, "a stack that fits must not report overflow");
}

static void test_stack_align(void)
{
    static cgl_panel_t p[2];
    cgl_widget_t *items[2];
    cgl_rect_t box = cgl_rect_wh(0, 0, 100, 40);

    items[0] = &p[0].base;
    items[1] = &p[1].base;

    /* CENTER: a 10 tall item in a 40 tall box starts 15 down. */
    cgl_panel_init(&p[0], "a", cgl_rect_wh(0, 0, 20, 10), C1, C1);
    cgl_panel_init(&p[1], "b", cgl_rect_wh(0, 0, 20, 10), C2, C2);
    cgl_layout_stack(items, 2u, box, CGL_LAYOUT_ROW, 4, CGL_LAYOUT_CENTER);
    CHECK(p[0].base.frame.y0 == 15, "CENTER on a row is the middle (got %d)", (int)p[0].base.frame.y0);

    cgl_layout_stack(items, 2u, box, CGL_LAYOUT_ROW, 4, CGL_LAYOUT_END);
    CHECK(p[0].base.frame.y1 == 39, "END on a row is the bottom edge (got %d)", (int)p[0].base.frame.y1);

    /* The same three on a column: the cross axis is x now. */
    cgl_layout_stack(items, 2u, box, CGL_LAYOUT_COL, 4, CGL_LAYOUT_START);
    CHECK(p[0].base.frame.y0 == 0 && p[1].base.frame.y0 == 14,
          "a column packs downwards (got %d, %d)", (int)p[0].base.frame.y0, (int)p[1].base.frame.y0);
    CHECK(p[0].base.frame.x0 == 0, "START on a column is the left edge (got %d)", (int)p[0].base.frame.x0);

    cgl_layout_stack(items, 2u, box, CGL_LAYOUT_COL, 4, CGL_LAYOUT_END);
    CHECK(p[0].base.frame.x1 == 99, "END on a column is the right edge (got %d)", (int)p[0].base.frame.x1);
}

/* -------------------------------------------------------------------------- */
/* 2. equal splitting                                                         */
/* -------------------------------------------------------------------------- */

static void test_stack_equal(void)
{
    static cgl_panel_t p[3];
    cgl_widget_t *items[3];
    cgl_rect_t box = cgl_rect_wh(10, 10, 101, 40);
    int16_t w0;
    int16_t w1;
    int16_t w2;
    uint8_t i;

    for (i = 0u; i < 3u; i++)
    {
        cgl_panel_init(&p[i], "e", cgl_rect_wh(0, 0, 1, 1), C1, C1);
        items[i] = &p[i].base;
    }
    cgl_layout_stack_equal(items, 3u, box, CGL_LAYOUT_ROW, 5);
    dump("equal", items, 3u);

    w0 = cgl_rect_width(p[0].base.frame);
    w1 = cgl_rect_width(p[1].base.frame);
    w2 = cgl_rect_width(p[2].base.frame);

    CHECK((w0 - w1 <= 1) && (w1 - w0 <= 1) && (w1 - w2 <= 1) && (w2 - w1 <= 1),
          "no slot may differ from another by more than one pixel (%d %d %d)",
          (int)w0, (int)w1, (int)w2);
    CHECK(p[2].base.frame.x1 == box.x1, "the row ends flush with the box (got %d, want %d)",
          (int)p[2].base.frame.x1, (int)box.x1);
    CHECK(cgl_rect_height(p[0].base.frame) == 40, "equal splitting stretches the cross axis (got %d)",
          (int)cgl_rect_height(p[0].base.frame));

    /* Too small for even one slot each: refused and counted. */
    {
        uint32_t before = cgl_layout_rejected();
        cgl_layout_stack_equal(items, 3u, cgl_rect_wh(0, 0, 8, 10), CGL_LAYOUT_ROW, 4);
        CHECK(cgl_layout_rejected() == (before + 1u), "a box too small for the slots must be refused");
    }
}

/* -------------------------------------------------------------------------- */
/* 3. grid and spans                                                          */
/* -------------------------------------------------------------------------- */

static void test_grid(void)
{
    static cgl_panel_t p[6];
    cgl_widget_t *items[6];
    cgl_rect_t box = cgl_rect_wh(10, 10, 100, 60);
    cgl_rect_t span;
    uint8_t i;

    for (i = 0u; i < 6u; i++)
    {
        cgl_panel_init(&p[i], "g", cgl_rect_wh(0, 0, 1, 1), C1, C1);
        items[i] = &p[i].base;
    }
    cgl_layout_grid(items, 6u, box, 3u, 2u, 4, 4);
    dump("grid 3x2", items, 6u);

    /* 100 wide with two gaps of 4 -> cells of (100-8)/3 = 30, leftover at the
       far edge; 60 tall with one gap of 4 -> cells of 28. */
    CHECK(p[0].base.frame.x0 == 10 && p[0].base.frame.y0 == 10, "cell (0,0) is the box corner");
    CHECK(p[1].base.frame.x0 == 44, "cell (1,0) is one cell plus one gap across (got %d)",
          (int)p[1].base.frame.x0);
    CHECK(p[3].base.frame.y0 == 42, "cell (0,1) is one cell plus one gap down (got %d)",
          (int)p[3].base.frame.y0);
    CHECK(cgl_rect_width(p[0].base.frame) == 30, "cell width is the box divided (got %d)",
          (int)cgl_rect_width(p[0].base.frame));

    /* A span of two columns is two cells plus the gap between them. */
    span = cgl_layout_cell(box, 3u, 2u, 4, 4, 0u, 0u, 2u, 1u);
    CHECK(cgl_rect_width(span) == 64, "a 2-column span is 2 cells + 1 gap (got %d)",
          (int)cgl_rect_width(span));
    CHECK(span.x1 <= box.x1, "a span must never run outside the box");

    /* Degenerate grids are refused and counted, and give back an empty rect. */
    {
        uint32_t before = cgl_layout_rejected();

        CHECK(cgl_rect_is_empty(cgl_layout_cell(box, 0u, 2u, 4, 4, 0u, 0u, 1u, 1u)),
              "cols = 0 must give back an empty rectangle");
        cgl_layout_grid(items, 6u, box, 2u, 2u, 4, 4); /* six items, four cells */
        CHECK(cgl_layout_rejected() >= (before + 2u),
              "a grid with more items than cells must be refused (got %lu, want >= %lu)",
              (unsigned long)cgl_layout_rejected(), (unsigned long)(before + 2u));
    }
}

/* -------------------------------------------------------------------------- */
/* 4. overflow                                                                */
/* -------------------------------------------------------------------------- */

static void test_overflow(void)
{
    static cgl_panel_t p[3];
    cgl_widget_t *items[3];
    uint32_t before = cgl_layout_overflow();
    uint8_t i;

    for (i = 0u; i < 3u; i++)
    {
        cgl_panel_init(&p[i], "o", cgl_rect_wh(0, 0, 40, 10), C1, C1);
        items[i] = &p[i].base;
    }
    /* Three 40-wide items with a gap of 5 need 130 px and get 100: the third
       one ends at 129, so it is the one that overflows. */
    cgl_layout_stack(items, 3u, cgl_rect_wh(0, 0, 100, 20), CGL_LAYOUT_ROW, 5, CGL_LAYOUT_START);
    CHECK(cgl_layout_overflow() == (before + 1u),
          "the item past the far edge must be counted (got %lu, want %lu)",
          (unsigned long)cgl_layout_overflow(), (unsigned long)(before + 1u));
    /* Nothing is clipped or squeezed: the third item is where the arithmetic
       puts it, which is what makes the counter useful instead of cosmetic. */
    CHECK(p[2].base.frame.x0 == 90, "an overflowing item is placed, not clamped (got %d)",
          (int)p[2].base.frame.x0);
}

/* -------------------------------------------------------------------------- */
/* 5. the picture                                                             */
/* -------------------------------------------------------------------------- */

static void test_gallery(void)
{
    static cgl_panel_t row[3];
    static cgl_panel_t col[3];
    static cgl_panel_t grid[4];
    cgl_widget_t *r[3];
    cgl_widget_t *c[3];
    cgl_widget_t *g[4];
    uint8_t i;

    for (i = 0u; i < 3u; i++)
    {
        cgl_panel_init(&row[i], "row", cgl_rect_wh(0, 0, 1, 1), (i == 0u) ? C1 : ((i == 1u) ? C2 : C3), C1);
        cgl_panel_init(&col[i], "col", cgl_rect_wh(0, 0, 1, 1), (i == 0u) ? C1 : ((i == 1u) ? C2 : C3), C1);
        r[i] = &row[i].base;
        c[i] = &col[i].base;
    }
    for (i = 0u; i < 4u; i++)
    {
        cgl_panel_init(&grid[i], "grid", cgl_rect_wh(0, 0, 1, 1), (i & 1u) ? C2 : C1, C1);
        g[i] = &grid[i].base;
    }

    cgl_layout_stack_equal(r, 3u, cgl_rect_wh(8, 8, 300, 26), CGL_LAYOUT_ROW, 6);
    cgl_layout_stack_equal(c, 3u, cgl_rect_wh(8, 42, 140, 60), CGL_LAYOUT_COL, 4);
    cgl_layout_grid(g, 4u, cgl_rect_wh(160, 42, 150, 60), 2u, 2u, 6, 6);

    scene_begin();
    cgl_panel_init(&s_root, "root", cgl_rect_wh(0, 0, FB_W, FB_H), CGL_RGB565(16, 18, 24), CGL_RGB565(16, 18, 24));
    for (i = 0u; i < 3u; i++)
    {
        CHECK(cgl_widget_add_child(&s_root.base, r[i]), "row child %d attached", (int)i);
        CHECK(cgl_widget_add_child(&s_root.base, c[i]), "column child %d attached", (int)i);
    }
    for (i = 0u; i < 4u; i++)
    {
        CHECK(cgl_widget_add_child(&s_root.base, g[i]), "grid child %d attached", (int)i);
    }
    render();

    /* The picture is only worth anything if the widgets really are where the
       layout put them, so one pixel of each is checked. */
    CHECK(PX(row[0].base.frame.x0 + 2, row[0].base.frame.y0 + 2) == C1, "row[0] painted at its frame");
    CHECK(PX(row[2].base.frame.x1 - 2, row[2].base.frame.y0 + 2) == C3, "row[2] painted at its frame");
    CHECK(PX(grid[3].base.frame.x1 - 2, grid[3].base.frame.y1 - 2) == C2, "grid[3] painted at its frame");

    img_dump_ppm("build/layout_test.ppm", 0, s_fb, FB_W, FB_H);
    img_dump_bmp("build/layout_test.bmp", 0, s_fb, FB_W, FB_H);
}

/* -------------------------------------------------------------------------- */

int main(void)
{
    printf("layout_test\n");

    test_stack_row();
    test_stack_align();
    test_stack_equal();
    test_grid();
    test_overflow();
    test_gallery();

    if (s_fails != 0)
    {
        printf("layout_test: %d FAILURE(S)\n", s_fails);
        return 1;
    }
    printf("layout_test: ok (wrote build/layout_test.ppm / .bmp)\n");
    return 0;
}
