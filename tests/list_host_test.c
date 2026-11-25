// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    list_host_test.c
  * @brief   Spec of the scrolling list (src/core/cgl_list.c).
  *
  *  A list is where "input" stops being simple, because one gesture has to mean
  *  two things. The test is therefore built around the **arbitration** rather than
  *  around the picture:
  *
  *   1. the view arithmetic is exact and clamped -- `first` never leaves
  *      `0..count-visible`, and `cgl_list_select()` scrolls the **least** amount
  *      that makes the row visible (selecting a row that is already on screen must
  *      not move the list, or walking with up/down would scroll constantly);
  *   2. touch: the cursor follows the finger **down**, the callback fires on
  *      **release**, and only when the gesture did not scroll -- a drag past half a
  *      row cancels the pick; a release outside the list cancels it too;
  *   3. the view moves one whole row per row height of finger travel, so a drag is
  *      continuous while the picture stays on row boundaries;
  *   4. `on_select` belongs to the **user**: `cgl_list_select()` never fires it and
  *      `cgl_list_activate()` always does (the slider's `on_change` rule);
  *   5. the list consumes **no** key events -- the framework has no key codes, so
  *      the page maps its own keys onto move/activate, and a key it does not know
  *      about must stay available to whoever does;
  *   6. the two derived looks are exact colours: an unfocused cursor is the
  *      framework's half-way mix and a disabled list is the framework's own
  *      disabled mix, so "dimmed" means one thing everywhere;
  *   7. replacing the items **clamps** rather than resets (a refresh must not jump
  *      the cursor to the top), and a NULL array with rows to show is refused and
  *      counted;
  *   8. layout measurements: the visible count is `ceil(h / row_h)`, the
  *      scrollbar exists only when it has rows beside it, and its thumb sits at the
  *      top when `first` is 0 and at the bottom at the end -- both with exact
  *      geometry;
  *   9. self-clearing, including the row slices, and no-op setters damaging nothing.
  *
  *  Build & run
  *  -----------
  *      cmake -B build/host -DCYTGL_BUILD_TESTS=ON
  *      cmake --build build/host
  *      ctest --test-dir build/host -R list_test --output-on-failure
  *
  *  Writes build/list_test.ppm / .bmp.
  ******************************************************************************
  */
#include <stdio.h>

#include <cytgl/cgl_list.h>
#include <cytgl/cytgl_config.h>
#include "test_image_out.h"

#define FB_W CGL_CFG_SCREEN_W
#define FB_H CGL_CFG_SCREEN_H

#define PX(x, y) s_fb[((int32_t)(y) * (int32_t)FB_W) + (int32_t)(x)]

#define C_BG CGL_RGB565(16, 18, 24)
#define C_FG CGL_RGB565(238, 232, 213)
#define C_SEL CGL_RGB565(40, 92, 148)
#define C_SELTXT CGL_RGB565(255, 255, 255)
#define C_BAR CGL_RGB565(200, 120, 40)
#define C_OUT CGL_RGB565(0, 255, 0) /* sentinel */

/* Frame 120 x 60 at (20, 20), rows 16 px high. 60 / 16 = 3.75, so the list shows
   **four** rows and the fourth is clipped by 12 px -- which is exactly the case
   `ceil` exists for. */
#define LX 20
#define LY 20
#define LW 120
#define LH 60
#define ROW_H 16
#define VISIBLE 4 /* ceil(60 / 16) */
#define ITEMS 10
#define MAX_FIRST (ITEMS - VISIBLE) /* 6 */
#define BAR_W CGL_CFG_LIST_BAR_W

static cgl_color_t s_fb[FB_W * FB_H];
static cgl_canvas_t s_canvas;
static cgl_list_t s_l;

static int s_fails = 0;
static int s_picks = 0;
static uint32_t s_damage = 0u;

static const char *const LABELS[ITEMS] = {
    "alpha", "bravo", "charlie", "delta", "echo",
    "foxtrot", "golf", "hotel", "india", "juliet"
};

static cgl_list_item_t s_items[ITEMS];

/* The L from icon_host_test, so a row's icon is a shape whose edges are known. */
static const uint8_t M8[8] = {
    0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0x01u, 0xFFu,
};
static const cgl_icon_mask_t MASK8 = { 8u, 8u, 8u, M8 };

/* Two rows with neither text nor icon: the frame must then be pure background,
   which is the baseline the icon is added against a few lines below. */
static const cgl_list_item_t ICON_ROWS[2] = {
    { "", NULL },
    { "", NULL },
};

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

static void on_pick(cgl_list_t *l, void *user)
{
    s_picks++;
    (void)l;
    (void)user;
}

static void damage_sink(cgl_rect_t r, void *user)
{
    (void)r;
    (void)user;
    s_damage++;
}

static cgl_rect_t frame(void)
{
    return cgl_rect_wh(LX, LY, LW, LH);
}

static void list_begin(const cgl_list_item_t *items, uint16_t count)
{
    int i;

    cgl_list_init(&s_l, "list", frame(), &cgl_font_8x16, C_BG, C_FG, C_SEL, C_SELTXT, C_BAR);
    cgl_list_set_row_height(&s_l, ROW_H);
    cgl_list_set_on_select(&s_l, on_pick, NULL);
    cgl_list_set_items(&s_l, items, count);
    cgl_list_set_focused(&s_l, true);
    s_picks = 0;
    (void)i;
}

static void scene(void)
{
    int32_t i;

    for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
    {
        s_fb[i] = C_OUT;
    }
    cgl_canvas_init(&s_canvas, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);
    cgl_widget_draw_tree(&s_l.base, &s_canvas);
}

static bool ev_send(uint8_t kind, int16_t x, int16_t y)
{
    cgl_event_t ev;

    ev.kind = kind;
    ev.key = 0u;
    ev.x = x;
    ev.y = y;
    ev.hold_ms = 0u;
    return cgl_widget_dispatch_event(&s_l.base, &ev);
}

/** y of the top of visible slot `i` (slot 0 = the first drawn row). */
static int16_t slot_y(int i)
{
    return (int16_t)(LY + (i * ROW_H));
}

static int32_t count_of(cgl_color_t want)
{
    int32_t n = 0;
    int32_t i;

    for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
    {
        if (s_fb[i] == want)
        {
            n++;
        }
    }
    return n;
}

/** How many pixels of `want` are inside the frame. */
static int32_t count_in_frame(cgl_color_t want)
{
    int32_t n = 0;
    int16_t x;
    int16_t y;

    for (y = LY; y < (LY + LH); y++)
    {
        for (x = LX; x < (LX + LW); x++)
        {
            if (PX(x, y) == want)
            {
                n++;
            }
        }
    }
    return n;
}

/** Paint the list and report the cursor's plate: the first and last y whose
    left-most frame pixel is the selection colour. */
static void plate_extent(int16_t *y0, int16_t *y1)
{
    int16_t y;

    *y0 = -1;
    *y1 = -1;
    for (y = LY; y < (LY + LH); y++)
    {
        if (PX(LX, y) == C_SEL)
        {
            if (*y0 < 0) { *y0 = y; }
            *y1 = y;
        }
    }
}

int main(void)
{
    int i;

    for (i = 0; i < ITEMS; i++)
    {
        s_items[i].text = LABELS[i];
        s_items[i].icon = NULL;
    }

    printf("=== cgl_list: rows, a cursor, and two meanings for one gesture ===\n");
    printf("sizeof(cgl_list_t) = %u B,  frame %dx%d, row %d px -> %d visible of %d items\n\n",
           (unsigned)sizeof(cgl_list_t), LW, LH, ROW_H, VISIBLE, ITEMS);

    /* ----------------------------------------------------------------------- */
    printf("== 1) Layout arithmetic and the scroll range ===\n");
    /* ----------------------------------------------------------------------- */
    {
        list_begin(s_items, ITEMS);
        CHECK(cgl_list_visible_count(&s_l) == VISIBLE,
              "the visible count is ceil(60/16) = %d, counting the clipped last row", VISIBLE);
        CHECK(cgl_list_first_visible(&s_l) == 0u, "a fresh list starts at the top");
        CHECK(cgl_list_selected(&s_l) == CGL_LIST_NONE, "with no cursor");

        cgl_list_scroll(&s_l, 100);
        CHECK(cgl_list_first_visible(&s_l) == MAX_FIRST,
              "scrolling past the end clamps to count - visible = %d", MAX_FIRST);
        cgl_list_scroll(&s_l, -100);
        CHECK(cgl_list_first_visible(&s_l) == 0u, "and past the top clamps to 0");

        /* The least-scroll property: this is what makes walking a list with
           up/down still. */
        cgl_list_select(&s_l, 3u);
        CHECK(cgl_list_first_visible(&s_l) == 0u, "selecting an already-visible row does not scroll");
        cgl_list_select(&s_l, 4u);
        CHECK(cgl_list_first_visible(&s_l) == 1u, "selecting the first row past the edge scrolls by exactly one");
        cgl_list_select(&s_l, 5u);
        CHECK(cgl_list_first_visible(&s_l) == 2u, "and the next one scrolls one more");
        cgl_list_select(&s_l, 2u);
        CHECK(cgl_list_first_visible(&s_l) == 2u, "walking back inside the window does not scroll");
        cgl_list_select(&s_l, 1u);
        CHECK(cgl_list_first_visible(&s_l) == 1u, "reaching the top edge scrolls by one");
        cgl_list_select(&s_l, 0u);
        CHECK(cgl_list_first_visible(&s_l) == 0u, "and selecting row 0 puts the view at the top");
        cgl_list_select(&s_l, 9u);
        CHECK(cgl_list_first_visible(&s_l) == MAX_FIRST, "the last row is brought in with the view at the end");

        /* The cursor plate is the selected row's slice, exactly. */
        scene();
        {
            int16_t y0;
            int16_t y1;

            plate_extent(&y0, &y1);
            printf("     cursor on row 9: plate y %d..%d (expected %d..%d)\n",
                   (int)y0, (int)y1, (int)slot_y(9 - MAX_FIRST), (int)(LY + LH - 1));
            CHECK((y0 == slot_y(9 - MAX_FIRST)) && (y1 == (int16_t)(LY + LH - 1)),
                  "the cursor's plate is the slice the row occupies, clipped by the frame");
        }
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 2) Self-clearing, and the scrollbar's exact geometry ===\n");
    /* ----------------------------------------------------------------------- */
    {
        int32_t sentinel_inside;
        int16_t x;
        int16_t y;

        list_begin(s_items, ITEMS);
        scene();

        sentinel_inside = 0;
        for (y = LY; y < (LY + LH); y++)
        {
            for (x = LX; x < (LX + LW); x++)
            {
                if (PX(x, y) == C_OUT) { sentinel_inside++; }
            }
        }
        CHECK(sentinel_inside == 0, "no sentinel survives inside the frame (%d did)", (int)sentinel_inside);
        CHECK(PX(LX - 1, LY) == C_OUT, "and nothing is drawn outside it");
        printf("     frame %d px = bg %d + bar %d + text %d (%d sentinel left over)\n",
               (int)(LW * LH), (int)count_of(C_BG), (int)count_of(C_BAR),
               (int)count_of(C_FG), (int)sentinel_inside);
        /* The strong form of "self-clearing": every pixel inside the frame is one of
           the list's own colours, so nothing the page drew before survives and
           nothing outside the frame was touched. */
        CHECK((count_of(C_BG) + count_of(C_BAR) + count_of(C_FG)) == (int32_t)(LW * LH),
              "every pixel of the frame is background, scrollbar or text -- and nothing else");
        CHECK(count_of(C_FG) > 0, "the row labels really are drawn (%d px of ink)", (int)count_of(C_FG));

        /* The bar is 3 px on the right edge, thumb = 60 * 4 / 10 = 24 px, and at
           first = 0 it sits at the top. */
        printf("     bar thumb: %d px tall at x %d..%d\n",
               (int)((LH * VISIBLE) / ITEMS), (int)(LX + LW - BAR_W), (int)(LX + LW - 1));
        CHECK(count_of(C_BAR) == (int32_t)(((LH * VISIBLE) / ITEMS) * BAR_W),
              "the thumb is (h * visible / count) rows of %d px -- %d pixels", BAR_W,
              (int)(((LH * VISIBLE) / ITEMS) * BAR_W));
        CHECK(PX(LX + LW - 1, LY) == C_BAR, "the thumb starts at the frame's top when the view is at the start");
        CHECK(PX(LX + LW - 1, LY + 1) == C_BAR, "and is %d px wide", BAR_W);
        CHECK(PX(LX + LW - 1 - BAR_W, LY) == C_BG, "the pixel left of it is an ordinary row");

        cgl_list_scroll(&s_l, MAX_FIRST);
        scene();
        CHECK(PX(LX + LW - 1, LY + LH - 1) == C_BAR, "at the end of the list the thumb reaches the bottom");
        CHECK(PX(LX + LW - 1, LY) == C_BG, "and has left the top");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 3) Focus and disabled are the framework's own mixes, exactly ===\n");
    /* ----------------------------------------------------------------------- */
    {
        const cgl_color_t idle = cgl_color_lerp_q8(C_SEL, C_BG, 128u);
        const cgl_color_t dim = cgl_color_lerp_q8(C_FG, C_BG, 96u);

        list_begin(s_items, 3u); /* three rows: all visible, no scrollbar */
        cgl_list_select(&s_l, 0u);
        scene();
        CHECK(PX(LX, LY) == C_SEL, "a focused cursor paints the configured selection colour");

        cgl_list_set_focused(&s_l, false);
        scene();
        CHECK(PX(LX, LY) == idle, "an unfocused one is exactly cgl_color_lerp_q8(bg_sel, bg, 128)");
        CHECK(count_in_frame(C_SEL) == 0, "and the full selection colour is gone");

        cgl_list_set_focused(&s_l, true);
        cgl_list_set_disabled(&s_l, true);
        scene();
        CHECK(cgl_list_is_disabled(&s_l), "the list reports itself disabled");
        CHECK(count_of(dim) > 0, "its text is exactly cgl_color_lerp_q8(fg, bg, 96)");
        CHECK(ev_send(CGL_EV_TOUCH_DOWN, LX + 4, LY + 4) == false, "and a disabled list ignores touch");
        CHECK(ev_send(CGL_EV_TOUCH_UP, LX + 4, LY + 4) == false, "both ends of the gesture");
        CHECK(s_picks == 0, "so nothing was picked");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 4) Touch: the cursor follows the finger down, the pick follows it up ===\n");
    /* ----------------------------------------------------------------------- */
    {
        list_begin(s_items, ITEMS);

        CHECK(ev_send(CGL_EV_TOUCH_DOWN, LX + 10, slot_y(1) + 4) == true, "a touch inside is consumed");
        CHECK(cgl_list_selected(&s_l) == 1u, "and moves the cursor to that row at once");
        CHECK(s_picks == 0, "but does not pick anything yet");
        CHECK(ev_send(CGL_EV_TOUCH_UP, LX + 10, slot_y(1) + 6) == true, "the release is consumed");
        CHECK(s_picks == 1, "and fires on_select exactly once");

        /* A release outside the list cancels the pick, the button's rule. */
        CHECK(ev_send(CGL_EV_TOUCH_DOWN, LX + 10, slot_y(2) + 4) == true, "down inside row 2");
        CHECK(ev_send(CGL_EV_TOUCH_UP, LX - 4, slot_y(2) + 4) == true, "up outside the list");
        CHECK(s_picks == 1, "cancels the pick (%d picks)", s_picks);

        /* A finger that never touched this list is not ours. */
        CHECK(ev_send(CGL_EV_TOUCH_DOWN, LX - 4, slot_y(0)) == false, "a touch outside is not consumed");
        CHECK(ev_send(CGL_EV_TOUCH_UP, LX - 4, slot_y(0)) == false, "nor its release");
        CHECK(ev_send(CGL_EV_TOUCH_MOVE, LX + 4, slot_y(0)) == false, "and a move with no press is ignored");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 5) One gesture, two meanings: a scroll is not a pick ===\n");
    /* ----------------------------------------------------------------------- */
    {
        list_begin(s_items, ITEMS);

        /* Which side of the threshold was it? Seven pixels of travel is under half
           a row (8), so this is still a pick. */
        CHECK(ev_send(CGL_EV_TOUCH_DOWN, LX + 10, slot_y(1) + 4) == true, "down on row 1");
        CHECK(ev_send(CGL_EV_TOUCH_MOVE, LX + 10, slot_y(1) + 11) == true, "moved 7 px (under half a row)");
        CHECK(cgl_list_first_visible(&s_l) == 0u, "the view has not moved: a whole row of travel is a whole row shown");
        CHECK(ev_send(CGL_EV_TOUCH_UP, LX + 10, slot_y(1) + 11) == true, "released in the same row");
        CHECK(s_picks == 1, "and it picked: a two-pixel wobble is still a tap");

        /* Now a real drag. 33 px is two whole rows, and past half a row. */
        list_begin(s_items, ITEMS);
        cgl_list_scroll(&s_l, 3);
        CHECK(cgl_list_first_visible(&s_l) == 3u, "the view starts at row 3");
        CHECK(ev_send(CGL_EV_TOUCH_DOWN, LX + 10, slot_y(2) + 4) == true, "down on a row");
        CHECK(ev_send(CGL_EV_TOUCH_MOVE, LX + 10, (int16_t)(slot_y(2) + 4 - 33)) == true, "dragged up 33 px");
        printf("     after a 33 px drag: first = %u (expected 5)\n", (unsigned)cgl_list_first_visible(&s_l));
        CHECK(cgl_list_first_visible(&s_l) == 5u, "the view moved by 33/16 = 2 whole rows");
        CHECK(ev_send(CGL_EV_TOUCH_UP, LX + 10, (int16_t)(slot_y(2) + 4 - 33)) == true, "released");
        CHECK(s_picks == 0, "and nothing was picked: the gesture was a scroll (%d picks)", s_picks);

        /* A drag that runs off the end of the list stops there and recovers when the
           finger comes back, because the anchor is the position at touch-down. */
        CHECK(ev_send(CGL_EV_TOUCH_DOWN, LX + 10, slot_y(0) + 4) == true, "down again");
        CHECK(ev_send(CGL_EV_TOUCH_MOVE, LX + 10, (int16_t)(slot_y(0) + 4 - 500)) == true, "dragged far past the end");
        CHECK(cgl_list_first_visible(&s_l) == MAX_FIRST, "the view clamps at the end");
        CHECK(ev_send(CGL_EV_TOUCH_MOVE, LX + 10, (int16_t)(slot_y(0) + 4 + 32)) == true, "the finger comes back below the anchor");
        CHECK(cgl_list_first_visible(&s_l) == 3u,
              "and the view follows the finger, not the clamp (%u)", (unsigned)cgl_list_first_visible(&s_l));
        (void)ev_send(CGL_EV_TOUCH_UP, LX + 10, (int16_t)(slot_y(0) + 4 + 32));
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 6) Keys are the page's, and on_select is the user's ===\n");
    /* ----------------------------------------------------------------------- */
    {
        cgl_event_t ev;

        list_begin(s_items, ITEMS);
        ev.kind = CGL_EV_KEY_DOWN;
        ev.key = 0u;
        ev.x = 0;
        ev.y = 0;
        ev.hold_ms = 0u;
        CHECK(cgl_widget_dispatch_event(&s_l.base, &ev) == false,
              "a key press is not consumed: the framework has no key codes");
        CHECK(cgl_list_selected(&s_l) == CGL_LIST_NONE, "and it did not move the cursor by itself");

        /* The page's own mapping, in three lines. */
        cgl_list_move(&s_l, 1);
        CHECK(cgl_list_selected(&s_l) == 0u, "the first move down adopts the top visible row");
        cgl_list_move(&s_l, 1);
        cgl_list_move(&s_l, 1);
        CHECK(cgl_list_selected(&s_l) == 2u, "and then steps one row at a time");
        cgl_list_move(&s_l, -1);
        CHECK(cgl_list_selected(&s_l) == 1u, "up steps back");
        CHECK(cgl_list_first_visible(&s_l) == 0u, "without scrolling while the cursor is inside the window");

        CHECK(s_picks == 0, "moving the cursor fires nothing");
        cgl_list_activate(&s_l);
        CHECK(s_picks == 1, "activate does -- it is the explicit 'do it now'");
        cgl_list_select(&s_l, 5u);
        CHECK(s_picks == 1, "but cgl_list_select() never fires on_select: %d picks", s_picks);

        /* Moving off both ends clamps rather than wrapping or refusing. */
        cgl_list_move(&s_l, 100);
        CHECK(cgl_list_selected(&s_l) == (ITEMS - 1), "moving past the end stops at the last row");
        CHECK(cgl_list_first_visible(&s_l) == MAX_FIRST, "and the view follows to the end");
        cgl_list_move(&s_l, -100);
        CHECK(cgl_list_selected(&s_l) == 0u, "and past the top stops at the first");
        CHECK(cgl_list_first_visible(&s_l) == 0u, "with the view back at the start");

        /* Page moves are the visible count, and the page needs to ask for it. */
        cgl_list_move_page(&s_l, 1);
        CHECK(cgl_list_selected(&s_l) == VISIBLE, "page down moves by exactly the visible count");

        cgl_list_select(&s_l, CGL_LIST_NONE);
        CHECK(cgl_list_selected(&s_l) == CGL_LIST_NONE, "the cursor can be cleared");
        cgl_list_activate(&s_l);
        CHECK(s_picks == 1, "and activating with no cursor does nothing");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 7) Replacing the items clamps; a NULL array is a refusal ===\n");
    /* ----------------------------------------------------------------------- */
    {
        const uint32_t before = cgl_list_rejected();
        static const cgl_list_item_t FEW[2] = { { "one", NULL }, { "two", NULL } };

        list_begin(s_items, ITEMS);
        cgl_list_select(&s_l, 8u);
        cgl_list_set_items(&s_l, FEW, 2u);
        CHECK(cgl_list_selected(&s_l) == 1u, "a shorter list clamps the cursor to its last row, not to the top");
        CHECK(cgl_list_first_visible(&s_l) == 0u, "and the view clamps with it");
        CHECK(cgl_list_rejected() == before, "a clamp is not a refusal");

        cgl_list_set_items(&s_l, NULL, 5u);
        CHECK(cgl_list_count(&s_l) == 2u, "a NULL array with rows to show is refused: the old items stand");
        CHECK(cgl_list_rejected() == (before + 1u), "and it is counted");

        cgl_list_set_items(&s_l, NULL, 0u);
        CHECK(cgl_list_count(&s_l) == 0u, "a NULL array with count 0 is the legal way to empty a list");
        CHECK(cgl_list_selected(&s_l) == CGL_LIST_NONE, "and clears the cursor");
        CHECK(cgl_list_rejected() == (before + 1u), "without counting anything");

        list_begin(s_items, ITEMS);
        cgl_list_select(&s_l, 99u);
        CHECK(cgl_list_selected(&s_l) == CGL_LIST_NONE, "selecting past the end is refused and moves nothing");
        CHECK(cgl_list_rejected() == (before + 2u), "and counted");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 8) A row's icon, and no-op setters ===\n");
    /* ----------------------------------------------------------------------- */
    {
        list_begin(ICON_ROWS, 2u);
        scene();
        /* Row 0 has no icon and an empty label: its slice must be pure background,
           except the scrollbar column (there is none: 2 rows fit in 4 slots). */
        CHECK(count_of(C_BG) == (int32_t)(LW * LH), "a row with neither icon nor text is background only");
        CHECK(count_of(C_FG) == 0, "and no ink at all");

        list_begin(ICON_ROWS, 2u);
        /* Give row 1 the icon by hand: the table is const, so build a mutable one. */
        {
            cgl_list_item_t two[2];

            two[0].text = "";
            two[0].icon = NULL;
            two[1].text = "";
            two[1].icon = &MASK8;
            cgl_list_set_items(&s_l, two, 2u);
            scene();
            /* The glyph is 8 px tall in a 16 px row, so it is centred: (16-8)/2 = 4. */
            CHECK(PX(LX + 2, slot_y(1) + 4) == C_FG,
                  "the icon is drawn at the row's left inset, vertically centred");
            CHECK(PX(LX + 2 + 7, slot_y(1) + 4 + 7) == C_FG, "and its whole mask is there");
            CHECK(PX(LX + 2, slot_y(0) + 4) == C_BG, "while the icon-less row above is untouched");
            CHECK(count_of(C_FG) == 15, "the L is 15 pixels of ink");
            CHECK(count_in_frame(C_BG) == (int32_t)(LW * LH - 15), "and the rest of the frame is background");
        }

        /* Damage discipline: the sink counts what the setters report. */
        list_begin(s_items, ITEMS);
        cgl_list_select(&s_l, 2u);
        cgl_widget_set_damage_sink(damage_sink, NULL);
        s_damage = 0u;
        cgl_list_set_row_height(&s_l, ROW_H);        /* same */
        cgl_list_set_font(&s_l, &cgl_font_8x16);     /* same */
        cgl_list_set_colors(&s_l, C_BG, C_FG, C_SEL, C_SELTXT, C_BAR); /* same */
        cgl_list_set_icon_gap(&s_l, s_l.gap);        /* same */
        cgl_list_set_focused(&s_l, true);            /* already */
        cgl_list_set_disabled(&s_l, false);          /* already */
        cgl_list_select(&s_l, 2u);                   /* same row, already visible */
        cgl_list_scroll(&s_l, 0);                    /* no movement */
        CHECK(s_damage == 0u, "seven no-op setters report no damage (%u did)", (unsigned)s_damage);
        cgl_list_select(&s_l, 3u);
        CHECK(s_damage == 1u, "and one real change reports exactly one");
        cgl_widget_set_damage_sink(NULL, NULL);
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 9) Gallery: a cursor, a scroll offset, icons and a disabled list ===\n");
    /* ----------------------------------------------------------------------- */
    {
        int32_t k;
        cgl_list_t g;
        static cgl_list_item_t rows[8];
        static const char *const NAMES[8] = {
            "alpha", "bravo", "charlie", "delta", "echo", "foxtrot", "golf", "hotel"
        };
        static const cgl_list_item_t ICONS[4] = {
            { "", &MASK8 }, { "", &MASK8 }, { "", &MASK8 }, { "", &MASK8 },
        };

        for (k = 0; k < (int32_t)(FB_W * FB_H); k++)
        {
            s_fb[k] = C_BG;
        }
        cgl_canvas_init(&s_canvas, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);

        for (k = 0; k < 8; k++)
        {
            rows[k].text = NAMES[k];
            rows[k].icon = ((k % 2) == 0) ? &MASK8 : NULL;
        }
        cgl_list_init(&g, "g1", cgl_rect_wh(10, 10, 140, 70), &cgl_font_8x16,
                      C_BG, C_FG, C_SEL, C_SELTXT, C_BAR);
        cgl_list_set_row_height(&g, 18u);
        cgl_list_set_items(&g, rows, 8u);
        cgl_list_set_focused(&g, true);
        cgl_list_select(&g, 2u);
        cgl_widget_draw_tree(&g.base, &s_canvas);

        cgl_list_init(&g, "g2", cgl_rect_wh(170, 10, 140, 70), &cgl_font_8x16,
                      C_BG, C_FG, C_SEL, C_SELTXT, C_BAR);
        cgl_list_set_row_height(&g, 18u);
        cgl_list_set_items(&g, rows, 8u);
        cgl_list_scroll(&g, 3);
        cgl_widget_draw_tree(&g.base, &s_canvas);

        cgl_list_init(&g, "g3", cgl_rect_wh(10, 90, 90, 40), &cgl_font_8x16,
                      C_BG, C_FG, C_SEL, C_SELTXT, C_BAR);
        cgl_list_set_row_height(&g, 20u);
        cgl_list_set_items(&g, ICONS, 4u);
        cgl_list_set_focused(&g, true);
        cgl_list_select(&g, 1u);
        cgl_widget_draw_tree(&g.base, &s_canvas);

        cgl_list_init(&g, "g4", cgl_rect_wh(120, 90, 90, 40), &cgl_font_8x16,
                      C_BG, C_FG, C_SEL, C_SELTXT, C_BAR);
        cgl_list_set_row_height(&g, 20u);
        cgl_list_set_items(&g, rows, 8u);
        cgl_list_set_disabled(&g, true);
        cgl_widget_draw_tree(&g.base, &s_canvas);

        cgl_list_init(&g, "g5", cgl_rect_wh(230, 90, 80, 40), &cgl_font_8x16,
                      C_BG, C_FG, C_SEL, C_SELTXT, C_BAR);
        cgl_list_set_row_height(&g, 8u); /* narrower than the font: rows are clipped */
        cgl_list_set_items(&g, rows, 8u);
        cgl_widget_draw_tree(&g.base, &s_canvas);

        img_dump_ppm("build/list_test.ppm", 0, s_fb, FB_W, FB_H);
        img_dump_bmp("build/list_test.bmp", 0, s_fb, FB_W, FB_H);
        printf("     wrote build/list_test.ppm / .bmp\n");
    }

    printf("\n%s (%d failing check(s))\n", (s_fails == 0) ? "PASS" : "FAIL", s_fails);
    return (s_fails == 0) ? 0 : 1;
}
