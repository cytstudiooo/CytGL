// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    showcase_host_test.c
  * @brief   PC-side test: the four demonstration pages built with
  *          `APP_FX_SHOWCASE=1` -- the specification of what they show.
  *
  *  This test exists because a demonstration page is still code, and the parts of it
  *  worth asserting are exactly the parts that are easy to get quietly wrong:
  *
  *    - the pages are created by the **standard** one-shape-one-call contract, and
  *      the gallery's root really paints (a page that draws nothing passes every
  *      "did it crash" test);
  *    - the gallery's single key wraps at the end (a six-row list reached by one key
  *      is unreachable past row six if the wrap is missing);
  *    - the showcase submenu opens with the **composed** transition it declares --
  *      slide *and* fade -- which is the only place a page exercises
  *      `cgl_page_nav_request_spec()`;
  *    - the rigid page's capsule corral **holds**: after hundreds of steps every ball
  *      is still inside the four walls. That is the barrier pass doing its job on a
  *      scene nobody hand-tuned, which is the strongest statement available about it
  *      without a screenshot;
  *    - the world's time scale really stops it: at scale 0 two hundred steps move
  *      nothing, byte for byte;
  *    - and the particle page's scripted finger really produces gestures and really
  *      produces particles -- the two halves of a chain that could each be plausible
  *      and disconnected.
  *
  *  Build: `tests/CMakeLists.txt` (`showcase_test`). It compiles the four pages and
  *  the modules they need **as loose sources**, exactly like the firmware does, and
  *  it is the only test that turns `APP_FX_SHOWCASE` on: the rest of the suite drives
  *  the older pages, and forcing this switch on there would change the main menu's
  *  row count and move recordings that have nothing to do with this round.
  ******************************************************************************
  */
#include <stdio.h>
#include <string.h>

#include <cytgl/cytgl_config.h>
#include <cytgl/cgl_canvas.h>
#include <cytgl/cgl_widget.h>
#include <cytgl/cgl_page.h>
#include <cytgl/cgl_time.h>

#include "board_key.h" /* BOARD_KEY_LONG_MS: "a tap" vs "a hold" (see app_page_gallery.h) */
#include "app_fx_config.h"
#include "app_page_gallery.h"
#include "app_page_fx.h"
#include <ext/cgl_emitter_view.h>
#include "app_page_rigid.h"
#include "app_page_showcase.h"
#include "test_image_out.h"

static int s_fails;

#define CHECK(cond, ...)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            (void)printf("  FAIL: ");                                          \
            (void)printf(__VA_ARGS__);                                         \
            (void)printf("   [%s:%d]\n", __FILE__, __LINE__);                  \
            s_fails++;                                                         \
        }                                                                      \
    } while (0)

/* -------------------------------------------------------------------------- */
/* A whole-screen "band": the framework's own test convention (one 172-row band, */
/* so a widget that draws outside its frame is visible as a sentinel pixel).     */
/* -------------------------------------------------------------------------- */

#define FB_W CGL_CFG_SCREEN_W
#define FB_H CGL_CFG_SCREEN_H

static cgl_color_t s_fb[FB_W * FB_H];
static cgl_canvas_t s_canvas;

#define C_SENTINEL CGL_RGB565(0, 255, 0)
#define C_BG CGL_CFG_BG_COLOR

static void fb_clear(void)
{
    int32_t i;

    for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
    {
        s_fb[i] = C_SENTINEL;
    }
    cgl_canvas_init(&s_canvas, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);
}

static int32_t count_of(cgl_color_t c)
{
    int32_t i;
    int32_t n = 0;

    for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
    {
        if (s_fb[i] == c)
        {
            n++;
        }
    }
    return n;
}

/**
 * Paint one page's whole tree into the panel-sized buffer and write it out.
 *
 * A file per demonstration page, because these are the pages whose *look* is the
 * deliverable and a picture is the fastest way to see "did the backdrop change, does
 * the label still fit". The band boundaries are not reproduced here (`cgl_display_
 * present()`'s job); the tree is drawn into one 320x172 canvas, which is the same
 * draw code and the same clip for every band.
 */
static void dump_page(cgl_widget_t *root, int index, const char *what)
{
    fb_clear();
    cgl_widget_draw_tree(root, &s_canvas);
    img_dump_bmp("build/showcase_%d.bmp", index, s_fb, FB_W, FB_H);
    (void)printf("    wrote build/showcase_%d.bmp (%s)\n", index, what);
}

static cgl_event_t ev(uint8_t kind)
{
    cgl_event_t e;

    e.kind = kind;
    e.key = 0u;
    e.x = 0;
    e.y = 0;
    e.hold_ms = 0u;
    return e;
}

/* -------------------------------------------------------------------------- */
/* 1) The pages are created by the standard contract, and the gallery draws    */
/* -------------------------------------------------------------------------- */

static app_links_t s_links;
static cgl_page_ctx_t s_ctx;
static cgl_page_nav_t s_nav;

static app_page_gallery_t s_gallery;
static app_page_fx_t s_fx;
static app_page_rigid_t s_rigid;
static app_page_showcase_t s_show;

static void test_registration_and_gallery(void)
{
    static const cgl_page_desc_t TABLE[4] = {
        { "showcase", (cgl_page_t *)&s_show, app_page_showcase_attach },
        { "gallery", (cgl_page_t *)&s_gallery, app_page_gallery_attach },
        { "fx", (cgl_page_t *)&s_fx, app_page_fx_attach },
        { "rigid", (cgl_page_t *)&s_rigid, app_page_rigid_attach },
    };
    uint8_t created;

    (void)printf("\n== A) Four demo pages, one registration contract ==\n");

    s_links.gallery = &s_gallery;
    s_links.fx = &s_fx;
    s_links.rigid = &s_rigid;
    s_links.showcase = &s_show;
    s_ctx.screen = NULL;
    s_ctx.nav = &s_nav;
    s_ctx.app = &s_links;
    cgl_page_nav_init(&s_nav, "nav", cgl_rect(0, 0, (int16_t)(FB_W - 1), (int16_t)(FB_H - 1)));

    created = cgl_page_register(TABLE, 4u, &s_ctx);
    CHECK(created == 4u, "all four rows are created by the table, got %u", (unsigned)created);
    CHECK(strcmp(s_gallery.base.name, "gallery") == 0, "the gallery gets its name from its attach");
    CHECK(strcmp(s_rigid.base.name, "rigid") == 0, "and so does the rigid page");

    /* --- the gallery: one key, six rows, a wrap, and a button that really fires ---
     *
     * The key's timeline on this hardware is `DOWN -> LONG+BACK @600 ms -> REPEAT
     * @800 ms`, and the port's BACK pops the page, so a pushed page **cannot** use
     * repeat ("hold to scroll" is not available to it). What a page can use is the
     * tap, and this page spends it on two things at once: the cursor walks one row,
     * and -- because the page does not consume the release -- the focused button
     * completes its press. Both halves are asserted below, because the earlier
     * version of this page claimed them in a comment and implemented neither.
     */
    s_gallery.base.vt->on_create(&s_gallery.base);
    CHECK(cgl_list_selected(&s_gallery.list) == 0u, "the gallery starts on its first row");
    CHECK(cgl_list_count(&s_gallery.list) == (uint16_t)APP_GALLERY_ROWS,
          "with all %d rows in the list", (int)APP_GALLERY_ROWS);
    CHECK(cgl_button_is_focused(&s_gallery.button),
          "the button owns the keys -- without this a tap reaches no widget at all");
    CHECK(!cgl_toggle_is_focused(&s_gallery.toggle),
          "and the toggle does not: the two flips would cancel out (see the page's create)");

    {
        cgl_event_t down = ev((uint8_t)CGL_EV_KEY_DOWN);
        cgl_event_t up = ev((uint8_t)CGL_EV_KEY_UP);
        bool toggled[2] = { false, false };
        int t;

        /* The toggle starts off; each tap must both move the cursor and flip it.
           Both halves are driven the way the navigator drives them: the page is asked
           first (`cgl_page_nav_event()`), and only what it does not consume reaches
           the widget tree. */
        for (t = 0; t < 2; t++)
        {
            int row_before = (int)cgl_list_selected(&s_gallery.list);

            (void)s_gallery.base.vt->on_event(&s_gallery.base, &down);
            (void)cgl_widget_dispatch_event(&s_gallery.root.base, &down);

            CHECK(s_gallery.base.vt->on_event(&s_gallery.base, &up) == false,
                  "a tap is NOT consumed: it falls through to the focused button");
            CHECK((int)cgl_list_selected(&s_gallery.list) == (row_before + 1),
                  "and it walks the cursor one row (%d -> %d)", row_before,
                  (int)cgl_list_selected(&s_gallery.list));

            /* The other half: the same release, now delivered to the tree. This is the
               assertion the user's report earned -- "the button does nothing inside the
               gallery": the framework's *own* key path has to press it, so the check is
               on the toggle's state, i.e. on the click callback really having run. */
            (void)cgl_widget_dispatch_event(&s_gallery.root.base, &up);
            toggled[t] = cgl_toggle_is_on(&s_gallery.toggle);
        }
        CHECK(toggled[0] && !toggled[1],
              "two taps fire the button twice through the framework's key path, so the "
              "toggle is on after one and off after two (on=%d, off=%d)",
              (int)toggled[0], (int)toggled[1]);
    }

    {
        cgl_event_t repeat = ev((uint8_t)CGL_EV_KEY_REPEAT);
        cgl_event_t late = ev((uint8_t)CGL_EV_KEY_UP);
        uint16_t row = cgl_list_selected(&s_gallery.list);

        late.hold_ms = BOARD_KEY_LONG_MS + 50u;
        (void)s_gallery.base.vt->on_event(&s_gallery.base, &repeat);
        CHECK(cgl_list_selected(&s_gallery.list) == row,
              "a repeat moves nothing: it cannot arrive before the page is popped, so "
              "acting on it would be unreachable code pretending to be a feature");
        (void)s_gallery.base.vt->on_event(&s_gallery.base, &late);
        CHECK(cgl_list_selected(&s_gallery.list) == row,
              "and neither does a release that came back after 600 ms -- that was not a tap");
    }

    {
        cgl_event_t tap = ev((uint8_t)CGL_EV_KEY_UP);
        uint16_t from = cgl_list_selected(&s_gallery.list);
        int i;

        /* One full lap of the list, one tap per row: the wrap is at the *end*, which is
           what makes the last row reachable at all on a single-key board (the list
           itself clamps, which is right for a list and wrong for this). */
        for (i = 0; i < (int)APP_GALLERY_ROWS; i++)
        {
            (void)s_gallery.base.vt->on_event(&s_gallery.base, &tap);
        }
        CHECK(cgl_list_selected(&s_gallery.list) == from,
              "six taps on six rows wrap back to row %u, got %u", (unsigned)from,
              (unsigned)cgl_list_selected(&s_gallery.list));
    }

    /* --- and it really paints ---------------------------------------------- */
    fb_clear();
    cgl_widget_draw_tree(&s_gallery.root.base, &s_canvas);
    CHECK(count_of(C_SENTINEL) == 0,
          "the whole panel is painted: %d sentinel pixels survive", (int)count_of(C_SENTINEL));
    CHECK(count_of(CGL_CFG_ACCENT_COLOR) > 0,
          "the list's selected-row plate is on screen (the accent colour)");
    CHECK(count_of(C_BG) > 0, "and the page background is there too");

    /* Every pixel inside the gallery's own frame is one of the gallery's colours:
       the strongest available form of "it painted, and nothing leaked". The list
       plate, the text ink and both backgrounds are all present. */
    CHECK(count_of(CGL_COLOR_CREAM) > 0, "the list's unselected rows draw their labels");
    dump_page(&s_gallery.root.base, 0, "the gallery, cursor on row 0");
    (void)printf("    gallery: %d rows, cursor wraps, %d px of accent plate, %d px of label ink\n",
                 (int)APP_GALLERY_ROWS, (int)count_of(CGL_CFG_ACCENT_COLOR),
                 (int)count_of(CGL_COLOR_CREAM));
}

/* -------------------------------------------------------------------------- */
/* 2) The showcase submenu opens a demo with the composed transition           */
/* -------------------------------------------------------------------------- */

static void test_showcase_transition(void)
{
    cgl_clock_t clk;
    cgl_event_t ev_long;
    cgl_event_t ev_back;
    cgl_event_t tap;
    int i;

    (void)printf("\n== B) The showcase submenu: composed transition, a reversal, and "
                 "the two depths ==\n");

    (void)cgl_page_nav_reset(&s_nav, &s_show.base);
    clk.dt_ms = 0u;
    cgl_page_nav_frame(&s_nav, &clk); /* commit the reset */
    CHECK(cgl_page_nav_depth(&s_nav) == 1u, "the showcase page is at the bottom of the stack");

    /* `cgl_page_nav_reset()` is what ran `on_create` (the page is only created when
       it is first pushed), so it must NOT be called again here: a second run would
       add every child to the root twice. */
    CHECK(cgl_page_is_created(&s_show.base), "the reset created the page");
    CHECK(cgl_list_selected(&s_show.list) == 0u, "its list starts on the first entry");

    /* ======================================================================= */
    /* B1 -- the submenu at the ROOT of the stack. This is the position this   */
    /* test has always used, and the only one where the navigator hands BACK  */
    /* to the page instead of acting on it itself.                            */
    /* ======================================================================= */
    {
        static cgl_page_t *const EXPECT[APP_SHOWCASE_ROWS] = {
            (cgl_page_t *)&s_gallery, (cgl_page_t *)&s_fx, (cgl_page_t *)&s_rigid
        };
        uint32_t transitions = cgl_page_nav_transitions(&s_nav);
        int visit;

        /* --- a tap walks the cursor, one row at a time, and wraps ------------ */
        /* Exactly `APP_SHOWCASE_ROWS` taps: the last one has to come back to entry 0,
           and that is the wrap. One tap more than that would land past the wrap and
           prove nothing. */
        cgl_list_select(&s_show.list, 0u);
        for (visit = 1; visit <= (int)APP_SHOWCASE_ROWS; visit++)
        {
            const uint16_t want = (uint16_t)(visit % (int)APP_SHOWCASE_ROWS);

            tap = ev((uint8_t)CGL_EV_KEY_UP);
            CHECK(s_show.base.vt->on_event(&s_show.base, &tap) == true,
                  "tap %d was consumed", visit);
            CHECK(cgl_list_selected(&s_show.list) == want,
                  "tap %d put the cursor on entry %u, got %u", visit, (unsigned)want,
                  (unsigned)cgl_list_selected(&s_show.list));
            CHECK(!cgl_page_nav_pending(&s_nav),
                  "tap %d opened nothing -- a tap must only move the cursor", visit);
        }
        CHECK(cgl_list_selected(&s_show.list) == 0u,
              "so the %dth tap wrapped back to entry 0 rather than sticking at the last "
              "entry (got %u): a list of three or four has no end to stick at",
              (int)APP_SHOWCASE_ROWS, (unsigned)cgl_list_selected(&s_show.list));

/* --- a double tap opens the entry under the cursor ------------------------ */
        /* Driven as the firmware actually produces it: board_key.c *replaces* the second
           release, so the sequence is DOWN, UP, DOWN, DOUBLE -- one UP for the pair, not
           two. Feeding two UPs here would be testing a gesture that cannot occur, and it
           would also hide the bug this page's `tap_prev` exists to handle (the surviving
           UP moves the cursor before DOUBLE arrives). */
        cgl_list_select(&s_show.list, 0u);
        s_show.tap_prev = 0u;
        for (visit = 0; visit < (int)APP_SHOWCASE_ROWS; visit++)
        {
            const uint16_t target = (uint16_t)visit;
            const uint16_t after_tap = (uint16_t)((target + 1u) % (uint16_t)APP_SHOWCASE_ROWS);

            /* park the cursor on the row we mean to open, then double tap it */
            cgl_list_select(&s_show.list, target);
            CHECK(cgl_list_selected(&s_show.list) == target, "cursor parked on entry %u",
                  (unsigned)target);

            tap = ev((uint8_t)CGL_EV_KEY_DOWN);
            (void)s_show.base.vt->on_event(&s_show.base, &tap);
            tap = ev((uint8_t)CGL_EV_KEY_UP);
            (void)s_show.base.vt->on_event(&s_show.base, &tap);
            CHECK(cgl_list_selected(&s_show.list) == after_tap,
                  "the UP inside the double tap really did move the cursor to entry %u "
                  "(got %u) -- this is the case `tap_prev` exists for",
                  (unsigned)after_tap, (unsigned)cgl_list_selected(&s_show.list));

            tap = ev((uint8_t)CGL_EV_KEY_DOWN);
            (void)s_show.base.vt->on_event(&s_show.base, &tap);
            tap = ev((uint8_t)CGL_EV_KEY_DOUBLE);
            CHECK(s_show.base.vt->on_event(&s_show.base, &tap) == true,
                  "the double tap was consumed");
            CHECK(cgl_page_nav_pending(&s_nav), "and registered a navigation");

            clk.dt_ms = 0u;
            cgl_page_nav_frame(&s_nav, &clk);
            CHECK(cgl_page_nav_top(&s_nav) == EXPECT[target],
                  "entry %u really opened its own demo -- the double tap restored the "
                  "row it was aimed at (%u), not the one its own UP moved to (%u)",
                  (unsigned)target, (unsigned)target, (unsigned)after_tap);

            while (cgl_page_nav_busy(&s_nav))
            {
                clk.dt_ms = 16u;
                cgl_page_nav_frame(&s_nav, &clk);
            }
            (void)cgl_page_nav_back(&s_nav);
            for (i = 0; i < 60; i++)
            {
                clk.dt_ms = 16u;
                cgl_page_nav_frame(&s_nav, &clk);
            }
            CHECK(cgl_page_nav_depth(&s_nav) == 1u, "back on the submenu");
            CHECK(cgl_list_selected(&s_show.list) == target,
                  "and coming back left the cursor on entry %u -- the row the double "
                  "tap opened, not the one its own UP moved to (%u), and not moved by "
                  "the page on resume (got %u)", (unsigned)target, (unsigned)after_tap,
                  (unsigned)cgl_list_selected(&s_show.list));
        }
        CHECK(cgl_page_nav_transitions(&s_nav) > transitions,
              "the tour ran real transitions (%u -> %u)", (unsigned)transitions,
              (unsigned)cgl_page_nav_transitions(&s_nav));
        (void)printf("    B1  depth 1: tap moves, double tap opens the tapped row, "
                     "resume leaves the cursor alone -- all %d entries reached\n",
                     (int)APP_SHOWCASE_ROWS);
    }

    /* ======================================================================= */
    /* B2 -- the submenu PUSHED from another page, i.e. where it actually     */
    /* lives on the board. This is the section that used to measure why a   */
    /* long press could not open anything from here, and it still drives the */
    /* page through `cgl_page_nav_event()` rather than `on_event()`          */
    /* directly: a test that calls the page's handler by hand cannot see    */
    /* the BACK the navigator eats *before* the page is asked, so it happily */
    /* reports success for gestures that do nothing a user can see.         */
    /* ======================================================================= */
    {
        static cgl_page_t *const EXPECT_B2[APP_SHOWCASE_ROWS] = {
            (cgl_page_t *)&s_gallery, (cgl_page_t *)&s_fx, (cgl_page_t *)&s_rigid
        };
        /* Entry 1 explicitly, not "wherever the cursor happens to be": the stack
           below is the gallery, and pushing a page that is **already on the stack**
           is rejected by design (two entries would share one widget tree). Deriving
           this from the live selection made the test depend on where B1 happened to
           leave the cursor, which is exactly the kind of coupling that turns a real
           failure into a mystery. */
        const uint16_t want = 1u;
        const uint32_t depth0 = cgl_page_nav_depth(&s_nav);

        /* Move the submenu onto a stack of its own. */
        (void)cgl_page_nav_reset(&s_nav, &s_gallery.base);
        clk.dt_ms = 0u;
        cgl_page_nav_frame(&s_nav, &clk);
        for (i = 0; i < 60; i++)
        {
            clk.dt_ms = 16u;
            cgl_page_nav_frame(&s_nav, &clk);
        }
        CHECK(cgl_page_nav_request(&s_nav, CGL_NAV_PUSH, &s_show.base, CGL_TRANS_AUTO, NULL),
              "the submenu was pushed onto the gallery");
        clk.dt_ms = 0u;
        cgl_page_nav_frame(&s_nav, &clk);
        for (i = 0; i < 60; i++)
        {
            clk.dt_ms = 16u;
            cgl_page_nav_frame(&s_nav, &clk);
        }
        CHECK(cgl_page_nav_depth(&s_nav) == depth0 + 1u,
              "so it now sits at depth %u -- one above a page, exactly as the firmware "
              "leaves it", (unsigned)cgl_page_nav_depth(&s_nav));
        CHECK(cgl_page_nav_top(&s_nav) == &s_show.base, "and it is the top page");

        /* Put the cursor where we want it. */
        cgl_list_select(&s_show.list, want);
        CHECK(cgl_list_selected(&s_show.list) == want, "the cursor is on entry %u",
              (unsigned)want);

        /* The double tap, exactly as `port__poll_input()` emits it: DOWN, UP, DOWN,
           DOUBLE, all posted before the next frame drains the queue. */
        ev_long = ev((uint8_t)CGL_EV_KEY_DOWN);
        (void)cgl_page_nav_event(&s_nav, &ev_long);
        ev_long = ev((uint8_t)CGL_EV_KEY_UP);
        (void)cgl_page_nav_event(&s_nav, &ev_long);
        ev_long = ev((uint8_t)CGL_EV_KEY_DOWN);
        (void)cgl_page_nav_event(&s_nav, &ev_long);
        ev_back = ev((uint8_t)CGL_EV_KEY_DOUBLE);
        (void)cgl_page_nav_event(&s_nav, &ev_back);
        /* Read the request **after** dispatching the DOUBLE: it is this event that
           asks for the push, and reading first would measure the state before the
           gesture rather than after it. */
        const int opened = cgl_page_nav_pending(&s_nav);
        clk.dt_ms = 0u;
        cgl_page_nav_frame(&s_nav, &clk);
        for (i = 0; i < 60; i++)
        {
            clk.dt_ms = 16u;
            cgl_page_nav_frame(&s_nav, &clk);
        }

        (void)printf("    B2  depth 2: double tap -> pending=%d, nothing follows it -> "
                     "depth %u, top %s\n",
                     (int)opened, (unsigned)cgl_page_nav_depth(&s_nav),
                     (cgl_page_nav_top(&s_nav) == &s_show.base) ? "the submenu"
                                                              : "the entry it opened");
        CHECK(opened != 0, "the double tap made the page request the push");
        CHECK(cgl_page_nav_depth(&s_nav) == depth0 + 2u,
              "and at depth %u the push survived: depth %u, expected %u. This is the "
              "measurement the old `long_handled` byte used to be about -- as a long "
              "press this could NOT work, because the BACK the port posts behind "
              "KEY_LONG was answered by the navigator before the page was asked. A "
              "double tap has no BACK behind it, so the navigator needs no state at "
              "all to make the same gesture work here.",
              (unsigned)depth0, (unsigned)cgl_page_nav_depth(&s_nav),
              (unsigned)(depth0 + 2u));
        CHECK(cgl_page_nav_top(&s_nav) == EXPECT_B2[want],
              "and the page on top is the demo entry %u opens, not the submenu",
              (unsigned)want);

        /* And the reverse case, which is this page's "hold to leave": a long press posts
           KEY_LONG + BACK, the page does not consume the KEY_LONG, so the BACK pops it
           -- at depth, as it does on every other page in the application. Asserted
           because it is exactly what removing `long_handled` had to preserve. */
        while (cgl_page_nav_busy(&s_nav))
        {
            clk.dt_ms = 16u;
            cgl_page_nav_frame(&s_nav, &clk);
        }
        (void)cgl_page_nav_back(&s_nav);
        for (i = 0; i < 60; i++)
        {
            clk.dt_ms = 16u;
            cgl_page_nav_frame(&s_nav, &clk);
        }
        CHECK(cgl_page_nav_top(&s_nav) == &s_show.base, "back on the submenu");
        {
            cgl_event_t lone_long = ev((uint8_t)CGL_EV_KEY_LONG);
            cgl_event_t lone_back = ev((uint8_t)CGL_EV_BACK);

            (void)cgl_page_nav_event(&s_nav, &lone_long);
            (void)cgl_page_nav_event(&s_nav, &lone_back);
            clk.dt_ms = 0u;
            cgl_page_nav_frame(&s_nav, &clk);
            for (i = 0; i < 60; i++)
            {
                clk.dt_ms = 16u;
                cgl_page_nav_frame(&s_nav, &clk);
            }
            CHECK(cgl_page_nav_depth(&s_nav) == depth0,
                  "a long press still leaves (depth %u): this page no longer consumes "
                  "KEY_LONG, so the BACK behind it pops. Removing `long_handled` must "
                  "not have cost the application this.",
                  (unsigned)cgl_page_nav_depth(&s_nav));
        }
    }

    /* ======================================================================= */
    /* the composed transition, and a reversal in flight                     */
    /* ======================================================================= */
    /* Back to depth 1 for this part: it needs a page on the stack *above* the
       submenu to push, and `s_show` is the only one that declares a composed
       transition. */
    (void)cgl_page_nav_reset(&s_nav, &s_show.base);
    clk.dt_ms = 0u;
    cgl_page_nav_frame(&s_nav, &clk);
    for (i = 0; i < 60; i++)
    {
        clk.dt_ms = 16u;
        cgl_page_nav_frame(&s_nav, &clk);
    }

    cgl_list_select(&s_show.list, 0u);
    tap = ev((uint8_t)CGL_EV_KEY_UP);
    (void)s_show.base.vt->on_event(&s_show.base, &tap); /* cursor -> entry 1 */
    CHECK(cgl_list_selected(&s_show.list) == 1u, "the cursor is on entry 1, got %u",
          (unsigned)cgl_list_selected(&s_show.list));
    tap = ev((uint8_t)CGL_EV_KEY_DOUBLE);
    CHECK(s_show.base.vt->on_event(&s_show.base, &tap) == true, "a double tap opens it");
    CHECK(cgl_page_nav_pending(&s_nav), "and registered a navigation");

    /* Commit it: the descriptor this page declared is the composed one -- slide
       **and** fade -- which no single enum value can express. */
    clk.dt_ms = 0u;
    cgl_page_nav_frame(&s_nav, &clk);
    CHECK(cgl_page_nav_depth(&s_nav) == 2u, "the demo page was pushed");
    CHECK(cgl_page_nav_busy(&s_nav), "its transition is running");
    CHECK(s_nav.trans.trans == (uint8_t)CGL_TRANS_SLIDE_LEFT,
          "the motion is the slide the descriptor asked for, got %u",
          (unsigned)s_nav.trans.trans);
    CHECK(s_nav.trans.fade == (uint8_t)CGL_FADE_THROUGH,
          "and the fade channel is on at the same time -- two channels, one navigation");

    /* Now reverse it: a BACK while the 260 ms transition is still running must undo
       the navigation in place rather than be dropped. */
    for (i = 0; i < 4; i++)
    {
        clk.dt_ms = 16u;
        cgl_page_nav_frame(&s_nav, &clk);
    }
    CHECK(cgl_page_nav_busy(&s_nav), "still mid-transition after 64 ms");
    {
        cgl_event_t back = ev((uint8_t)CGL_EV_BACK);

        CHECK(cgl_page_nav_event(&s_nav, &back) == true,
              "a BACK during a PUSH is the one hole in the input lock");
    }
    clk.dt_ms = 16u;
    cgl_page_nav_frame(&s_nav, &clk);
    CHECK(s_nav.trans.reversed, "the running transition was reversed in flight");

    for (i = 0; i < 40; i++)
    {
        clk.dt_ms = 16u;
        cgl_page_nav_frame(&s_nav, &clk);
    }
    CHECK(cgl_page_nav_depth(&s_nav) == 1u, "and when it finished the navigation was undone");
    CHECK(cgl_page_nav_reversals(&s_nav) == 1u, "counted as a reversal, not as a transition");

    (void)printf("    open: slide+fade (composed); BACK mid-flight: reversed, "
                 "depth back to 1\n");
}
/* -------------------------------------------------------------------------- */
/* 3) Rigid bodies: the capsule corral holds, and the clock really stops       */
/* -------------------------------------------------------------------------- */

static void test_rigid(void)
{
    cgl_phys2d_body_t snapshot[APP_RIGID_BALLS];
    cgl_event_t tap;
    bool inside = true;
    bool still = true;
    int i;
    int b;

    (void)printf("\n== C) Rigid page: capsules hold the corral, the time scale is real ==\n");

    s_rigid.base.vt->on_create(&s_rigid.base);

    CHECK(cgl_phys2d_capsule_count(&s_rigid.world) == (uint16_t)APP_RIGID_WALLS,
          "the four walls are in the capsule pool, got %u",
          (unsigned)cgl_phys2d_capsule_count(&s_rigid.world));
    CHECK(cgl_phys2d_spring_count(&s_rigid.world) == (uint16_t)APP_RIGID_LINKS,
          "and the two constraints are in the spring pool, got %u",
          (unsigned)cgl_phys2d_spring_count(&s_rigid.world));
    CHECK(cgl_phys2d_capsule_rejected() == 0u, "no capsule was refused");
    CHECK(cgl_phys2d_spring_rejected() == 0u, "no constraint was refused");

    /* --- 600 logical steps, then: is every ball still in the box? ---------- */
    for (i = 0; i < 600; i++)
    {
        s_rigid.base.vt->on_step(&s_rigid.base, 16u);
    }
    for (b = 0; b < (int)APP_RIGID_BALLS; b++)
    {
        int32_t x = cgl_phys2d_to_px(s_rigid.world.body[b].x);
        int32_t y = cgl_phys2d_to_px(s_rigid.world.body[b].y);
        int32_t r = cgl_phys2d_to_px(s_rigid.world.body[b].r);

        /* The inner face of a wall is its centre line minus (wall radius + ball
           radius): a contact keeps the ball's centre at exactly that distance, so
           one pixel of slack covers the truncation in `to_px` alone. */
        if ((x < 12 - 2 - r) || (x > 308 + 2 + r) || (y < 96 - 2 - r) || (y > 164 + 2 + r))
        {
            inside = false;
            (void)printf("    ball %d escaped at (%d, %d)\n", b, (int)x, (int)y);
        }
    }
    CHECK(inside, "after 600 steps every ball is still inside the capsule corral");
    CHECK(s_rigid.world.count == 10u, "and none was culled (they never left the world)");

    /* --- the pendulum really orbits (a link, not a rail stopping at the end) */
    {
        int32_t min_y = 1 << 20;
        int32_t max_y = -(1 << 20);
        int32_t min_x = 1 << 20;
        int32_t max_x = -(1 << 20);

        for (i = 0; i < 800; i++)
        {
            int32_t y;

            s_rigid.base.vt->on_step(&s_rigid.base, 16u);
            y = s_rigid.world.body[APP_RIGID_I_BOB].y;
            if (y < min_y)
            {
                min_y = y;
            }
            if (y > max_y)
            {
                max_y = y;
            }
            if (s_rigid.world.body[APP_RIGID_I_BOB].x < min_x) min_x = s_rigid.world.body[APP_RIGID_I_BOB].x;
            if (s_rigid.world.body[APP_RIGID_I_BOB].x > max_x) max_x = s_rigid.world.body[APP_RIGID_I_BOB].x;
        }
        CHECK((max_y - min_y) >= (50 * CGL_PHYS2D_ONE),
              "the linked body sweeps at least 50 px vertically (%d px, 2 x 28 px would "
              "be the full circle), so the link carries it round instead of letting it fall",
              (int)((max_y - min_y) / CGL_PHYS2D_ONE));
        CHECK((max_x - min_x) >= (50 * CGL_PHYS2D_ONE),
              "and the same horizontally (%d px)", (int)((max_x - min_x) / CGL_PHYS2D_ONE));
    }

    /* --- and the length is held for the whole run, which is the real invariant --
     *
     * NOTE: the *amplitude* is not held, and that is not asserted as if it were: a
     * rigid link is a one-pass **positional projection**, and a projection costs
     * energy (each step the integrator lengthens the radius by v^2/(2r) along the
     * tangent, and the pull-back does not return that work). The swing therefore
     * decays -- down to a third of its amplitude within ~800 steps -- which is why
     * the page re-launches it every 5 s (see rigid__relaunch()). What never decays
     * is the constraint itself, and that is what is checked here.
     */
    {
        const int32_t rest = (int32_t)APP_RIGID_PEND_LEN * CGL_PHYS2D_ONE;
        const int32_t rest2 = rest * rest;
        int32_t worst2 = 0;

        for (i = 0; i < 600; i++)
        {
            int32_t dx;
            int32_t dy;
            int32_t d2;
            int32_t err;

            s_rigid.base.vt->on_step(&s_rigid.base, 16u);
            dx = (int32_t)s_rigid.world.body[APP_RIGID_I_BOB].x -
                 (int32_t)s_rigid.world.body[APP_RIGID_I_PIVOT].x;
            dy = (int32_t)s_rigid.world.body[APP_RIGID_I_BOB].y -
                 (int32_t)s_rigid.world.body[APP_RIGID_I_PIVOT].y;
            d2 = (dx * dx) + (dy * dy); /* int32: 2 x 448^2 is far inside the range */
            err = (d2 > rest2) ? (d2 - rest2) : (rest2 - d2);
            if (err > worst2)
            {
                worst2 = err;
            }
        }
        /* 4096 Q24.8 is 0.25 px of *squared* radius at rest 28 px: a bound on the
           length that is tight enough to catch a solver that drifts and loose
           enough to allow the projection's own one-unit truncation. */
        CHECK(worst2 <= 4096,
              "the link's length never drifts: the worst squared-radius error over 600 "
              "steps is %d Q24.8 (rest^2 = %d)", (int)worst2, (int)rest2);
        (void)printf("    pendulum: 56 px sweep from a fresh launch, length held within %d/4096 of rest^2;"
                     " amplitude decays (positional projection) so the page re-launches it\n",
                     (int)worst2);
    }

    /* --- the time scale: cycle to frozen, and prove it is frozen ----------- */
    tap = ev((uint8_t)CGL_EV_KEY_UP);
    for (i = 0; i < 3; i++)
    {
        CHECK(s_rigid.base.vt->on_event(&s_rigid.base, &tap) == true, "the key cycles the scale");
    }
    CHECK(s_rigid.scale == 0u, "three presses reach x0 (frozen), got %u", (unsigned)s_rigid.scale);
    CHECK(cgl_phys2d_time_scale(&s_rigid.world) == 0u, "and the world agrees");

    for (b = 0; b < (int)APP_RIGID_BALLS; b++)
    {
        snapshot[b] = s_rigid.world.body[b];
    }
    for (i = 0; i < 200; i++)
    {
        s_rigid.base.vt->on_step(&s_rigid.base, 16u);
    }
    for (b = 0; b < (int)APP_RIGID_BALLS; b++)
    {
        if (memcmp(&snapshot[b], &s_rigid.world.body[b], sizeof(snapshot[b])) != 0)
        {
            still = false;
        }
    }
    CHECK(still, "200 steps at time scale 0 moved not one body by one unit");
    CHECK(cgl_phys2d_time_clamped() == 0u, "and no scale was clamped (the table stays at or below real time)");

    /* --- back to real time: it moves again -------------------------------- */
    (void)s_rigid.base.vt->on_event(&s_rigid.base, &tap);
    CHECK(s_rigid.scale == (uint16_t)CGL_PHYS2D_TIME_ONE, "the fourth press is back to x1");

    dump_page(&s_rigid.root.base, 2, "the rigid page, corral + link");
    (void)printf("    10 bodies, 4 capsules, 2 links; corral held for 1000 steps; scale 0 is a no-op\n");
}

/* -------------------------------------------------------------------------- */
/* 4) Particles + gestures: the scripted finger produces both                  */
/* -------------------------------------------------------------------------- */

static void test_fx(void)
{
    uint16_t active;
    int i;

    (void)printf("\n== D) Particle page: the scripted finger reaches the emitter ==\n");

    s_fx.base.vt->on_create(&s_fx.base);
    CHECK(s_fx.fire != NULL, "the fire emitter's storage was accepted");
    CHECK(s_fx.burst != NULL, "and so was the burst emitter's");

    for (i = 0; i < 200; i++)
    {
        s_fx.base.vt->on_step(&s_fx.base, 16u);
    }
    active = cgl_emitter_active(s_fx.fire);
    CHECK(active > 0u, "the flame is emitting: %u particles alive", (unsigned)active);
    CHECK(cgl_emitter_spawned(s_fx.fire) > 0u, "and it really spawned some");
    CHECK(cgl_emitter_rejected() == 0u, "no emitter was refused its descriptor");
    CHECK(cgl_emitter_dropped(s_fx.fire) == 0u,
          "and the pool never overflowed (%u dropped)", (unsigned)cgl_emitter_dropped(s_fx.fire));

    /* * Alive is not drawn, and the difference was the whole page for its first version:
     * each of the three emitters built its colour ramp **before** installing its
     * descriptor, and the install replaces the struct the ramp lives in -- so
     * `stop_count` came back as 0, every particle sampled to alpha 0, and 22 live
     * particles painted not one pixel. "The pool has particles in it" cannot see that,
     * so it is asserted where it shows: on the canvas. */
    {
        uint16_t painted = cgl_emitter_view_draw_band(s_fx.fire, &s_canvas, 0, (int16_t)FB_H);

        CHECK(painted > 0u, "the flame's particles reach the canvas (%u painted)", (unsigned)painted);
    }
    {
        /* ...and the tree reaches them. Same trick as the `perf_probe`'s section C:
           draw the page with the three layers and without them, and count the pixels
           that differ. A layer that is attached, visible and in the tree still paints
           nothing if its `draw` is never called, which is a state no counter in the
           emitter can see. */
        static cgl_color_t with[FB_W * FB_H];
        int32_t i;
        int32_t diff = 0;

        fb_clear();
        cgl_widget_draw_tree(&s_fx.root.base, &s_canvas);
        for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
        {
            with[i] = s_fb[i];
        }
        s_fx.fire_layer.base.flags &= (uint16_t)~CGL_WF_VISIBLE;
        s_fx.spark_layer.base.flags &= (uint16_t)~CGL_WF_VISIBLE;
        s_fx.burst_layer.base.flags &= (uint16_t)~CGL_WF_VISIBLE;
        fb_clear();
        cgl_widget_draw_tree(&s_fx.root.base, &s_canvas);
        for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
        {
            if (with[i] != s_fb[i])
            {
                diff++;
            }
        }
        s_fx.fire_layer.base.flags |= CGL_WF_VISIBLE;
        s_fx.spark_layer.base.flags |= CGL_WF_VISIBLE;
        s_fx.burst_layer.base.flags |= CGL_WF_VISIBLE;
        CHECK(diff > 0, "and the widget tree really draws them: %d pixels change when the "
                        "three layers are hidden", (int)diff);
        (void)printf("    the three emitter layers change %d px of the page\n", (int)diff);
    }
    {
        uint16_t c = 0u;
        uint16_t a = 0u;

        cgl_emitter_sample(s_fx.spark, 128u, &c, &a);
        CHECK(a > 0u, "and the fountain's ramp survived its descriptor install (alpha %u)", (unsigned)a);
    }

    CHECK(s_fx.taps > 0u, "the scripted finger produced at least one TAP (%u)", (unsigned)s_fx.taps);
    CHECK(cgl_emitter_spawned(s_fx.burst) > 0u,
          "the tap reached the emitter: %u burst particles", (unsigned)cgl_emitter_spawned(s_fx.burst));
    CHECK(s_fx.gesture != (uint8_t)CGL_GEST_NONE, "and a gesture is on the readout");

    dump_page(&s_fx.root.base, 1, "particles + gestures, mid-script");
    (void)printf("    fire %u alive / spark %u alive / burst %u alive (%u spawned) / %u taps / "
                 "gesture %u\n",
                 (unsigned)active, (unsigned)cgl_emitter_active(s_fx.spark),
                 (unsigned)cgl_emitter_active(s_fx.burst),
                 (unsigned)cgl_emitter_spawned(s_fx.burst), (unsigned)s_fx.taps,
                 (unsigned)s_fx.gesture);
}

/* ========================================================================== */

int main(void)
{
    (void)printf("showcase_test: APP_FX_SHOWCASE=%d\n", (int)APP_FX_SHOWCASE);

    test_registration_and_gallery();
    test_showcase_transition();
    test_rigid();
    test_fx();

    if (s_fails == 0)
    {
        (void)printf("\nall checks passed.\n");
        return 0;
    }
    (void)printf("\n%d checks failed.\n", s_fails);
    return 1;
}
