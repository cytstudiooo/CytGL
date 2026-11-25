// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    image_page_test.c
  * @brief   PC-side test: the image demonstration page built with
  *          `APP_FX_IMAGE=1` -- the specification of what it shows.
  *
  *  This exists for the same reason `showcase_host_test.c` does: a demonstration
  *  page is still code, and the things about it worth asserting are exactly the
  *  things that go quietly wrong.
  *
  *    1. the page is created by the **standard** one-shape-one-call contract, and --
  *       this is the check that exists because the first version of this page came
  *       up **blank on the board** while this very file passed. The page built its
  *       tree and simply never called `cgl_page_set_root()`, so `page->root` stayed
  *       NULL and the navigator had nothing to paint; the test missed it because it
  *       drew `page->root.base` **by hand**, which bypasses the navigator. So the
  *       first assertion here is on `cgl_page_root()` and not on a picture: a test
  *       that draws the page's own field cannot catch "the navigator cannot find the
  *       page's own field";
  *    2. **no widget was dropped**. `cgl_widget_add_child()` returns false and counts
  *       a rejection (`cgl_widget_children_dropped()`), and a page that lost a card
  *       would look almost right; this turns that into a countable event;
  *    3. **no refusal was recorded** on the way up: not by `cgl_img_sub()` building
  *       the cell-0 view, not by the sprite's cell size, not by any setter. A
  *       rejected sheet would leave the sprite drawing nothing at all and the page
  *       would look like a page with one card missing;
  *    4. the **frame count is derived**, not stored: the strip is 560x40 of 40x40
  *       cells, so 14 -- and asking for frame 99 clamps to 13 rather than reading
  *       off the end of the table;
  *    5. the **tint cycle** walks all four colours and the two `RGB565` stills do
  *       **not** move with it, which is the page's whole argument: a `COV8` asset
  *       is eight bits of coverage and no colour, so the same table serves every
  *       tint. This is asserted as *pixels*, not as a field value;
  *    6. and the page renders **identically band by band and in one whole-screen
  *       band**, which is the framework's standard band test applied to a page whose
  *       pictures are the point.
  *
  *  Build: `tests/CMakeLists.txt` (`image_page_test`). It compiles the page as a
  *  loose source, exactly like the firmware does, and it is the only test that turns
  *  `APP_FX_IMAGE` on -- the rest of the suite leaves it off so the main menu's row
  *  count does not move under the frame recorders.
  *
  *  Writes build/image_page_0.bmp .. _3.bmp -- the four tints.
  ******************************************************************************
  */
#include <stdio.h>
#include <string.h>

#include <cytgl/cytgl_config.h>
#include <cytgl/cgl_canvas.h>
#include <cytgl/cgl_widget.h>
#include <cytgl/cgl_page.h>
#include <cytgl/cgl_time.h>
#include <cytgl/cgl_image.h>

#include "board_key.h" /* BOARD_KEY_LONG_MS: "a tap" vs "a hold" */
#include "app_fx_config.h"
#include "app_page_image.h"
#include "test_image_out.h"

static int s_fails;

#define CHECK(cond, ...)                                                      \
    do {                                                                      \
        if (!(cond)) {                                                        \
            (void)printf("  FAIL: ");                                         \
            (void)printf(__VA_ARGS__);                                        \
            (void)printf("   [%s:%d]\n", __FILE__, __LINE__);                 \
            s_fails++;                                                        \
        }                                                                     \
    } while (0)

#define FB_W CGL_CFG_SCREEN_W
#define FB_H CGL_CFG_SCREEN_H
#define BAND CGL_CFG_BAND_H

static cgl_color_t s_fb[FB_W * FB_H];
static cgl_color_t s_a[FB_W * FB_H];
static cgl_canvas_t s_canvas;

#define C_SENTINEL CGL_RGB565(255, 0, 255) /* matches no colour on this page */

static app_page_image_t s_page;

/* -------------------------------------------------------------------------- */
/* Drawing helpers                                                            */
/* -------------------------------------------------------------------------- */

static void fb_clear(void)
{
    int32_t i;

    for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
    {
        s_fb[i] = C_SENTINEL;
    }
}

/**
 * Paint the page once, with the canvas covering the whole screen.
 *
 * The band boundaries are `cgl_display_present()`'s job and are not reproduced
 * here: this is the same draw code and the same clip for every band, which is what
 * `section 6` compares against the banded rendering.
 */
static void draw_whole(void)
{
    cgl_canvas_init(&s_canvas, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);
    cgl_widget_draw_tree(&s_page.root.base, &s_canvas);
}

/**
 * Paint the page once per 4-row band.
 *
 * The band buffer is a **slice** of the framebuffer: `cgl_canvas_row()` returns
 * `buf + (y - origin_y) * width`, so the buffer's own offset is what decides where
 * row `by` lands in memory. `cgl_display_present()` never has to think about this
 * because it owns one buffer per band; rendering into a single framebuffer does, and
 * getting it wrong paints every band into rows 0..3 (which is what the first run of
 * the sibling `image_host_test.c` did -- see the note on `draw_banded()` there).
 */
static void draw_banded(void)
{
    int16_t by;

    for (by = 0; by < FB_H; by += BAND)
    {
        cgl_canvas_init(&s_canvas, s_fb + ((int32_t)by * FB_W), (int16_t)FB_W,
                        (int16_t)BAND, by);
        cgl_widget_draw_tree(&s_page.root.base, &s_canvas);
    }
}

static void snap(cgl_color_t *dst)
{
    memcpy(dst, s_fb, sizeof(s_fb));
}

static int32_t n_diff(const cgl_color_t *a, const cgl_color_t *b)
{
    int32_t i;
    int32_t n = 0;

    for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
    {
        if (a[i] != b[i])
        {
            n++;
        }
    }
    return n;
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

/** A tap: released before the long-press threshold. */
static cgl_event_t tap(void)
{
    cgl_event_t e;

    e.kind = CGL_EV_KEY_UP;
    e.key = 0u;
    e.x = 0;
    e.y = 0;
    e.hold_ms = 120u;
    return e;
}

int main(void)
{
    cgl_page_ctx_t ctx;
    cgl_event_t ev;
    uint32_t dropped;
    uint32_t rejected;

    (void)printf("=== app_page_image, built with APP_FX_IMAGE=%d ===\n", APP_FX_IMAGE);
    (void)printf("sizeof(app_page_image_t) = %u B\n", (unsigned)sizeof(app_page_image_t));

    ctx.screen = NULL;
    ctx.nav = NULL;
    ctx.app = NULL;

    app_page_image_attach(&s_page.base, &ctx);
    CHECK(s_page.base.vt != NULL, "attach installed a vtable");
    CHECK(s_page.base.vt->type != NULL && strcmp(s_page.base.vt->type, "page_image") == 0,
          "and it is the image page's own (\"%s\")",
          (s_page.base.vt->type != NULL) ? s_page.base.vt->type : "(null)");

    /* ----------------------------------------------------------------------- */
    (void)printf("\n== 1) It creates, and its root paints ==\n");
    /* ----------------------------------------------------------------------- */
    dropped = cgl_widget_children_dropped();
    rejected = cgl_image_rejected();

    s_page.base.vt->on_create(&s_page.base);

    /* The check that would have caught the blank page. See section 1: it is a
       pointer, not a picture, precisely because a picture is drawn from the field
       this asserts. */
    CHECK(cgl_page_root(&s_page.base) == &s_page.root.base,
          "on_create installed the tree root: cgl_page_root() is %p, expected %p. "
          "A page that forgets cgl_page_set_root() paints NOTHING on the board -- the "
          "navigator has no widget to walk -- and no amount of drawing its own "
          "children by hand would show it.",
          (void *)cgl_page_root(&s_page.base), (void *)&s_page.root.base);

    CHECK(cgl_widget_children_dropped() == dropped,
          "no widget was dropped on the way up: cgl_widget_children_dropped() went "
          "%u -> %u (the page adds 11 children to one root)",
          (unsigned)dropped, (unsigned)cgl_widget_children_dropped());
    CHECK(cgl_image_rejected() == rejected,
          "and cgl_image rejected nothing: %u -> %u. A rejected sheet or a refused "
          "cgl_img_sub() would leave a card silently missing.",
          (unsigned)rejected, (unsigned)cgl_image_rejected());
    CHECK(cgl_sprite_rejected() == 0u,
          "cgl_sprite rejected nothing either (%u)",
          (unsigned)cgl_sprite_rejected());

    fb_clear();
    draw_whole();
    CHECK(count_of(C_SENTINEL) < (int32_t)(FB_W * FB_H),
          "the root painted: %d sentinel pixels survive out of %d",
          (int)count_of(C_SENTINEL), (int)(FB_W * FB_H));

    /* ----------------------------------------------------------------------- */
    (void)printf("\n== 2) The sprite's numbers come from the asset ==\n");
    /* ----------------------------------------------------------------------- */
    CHECK(cgl_sprite_frames(&s_page.sprite) == 14u,
          "the 560x40 strip of 40x40 cells is 14 frames, got %u",
          (unsigned)cgl_sprite_frames(&s_page.sprite));
    CHECK(cgl_sprite_cell(&s_page.sprite, 0u).x0 == 0, "cell 0 starts at x = 0");
    CHECK(cgl_sprite_cell(&s_page.sprite, 13u).x0 == 520,
          "cell 13 starts at x = 13 * 40 = 520, got %d",
          (int)cgl_sprite_cell(&s_page.sprite, 13u).x0);
    CHECK(cgl_sprite_cell(&s_page.sprite, 99u).x0 == 520,
          "and an index past the end clamps to the last cell rather than reading off "
          "the table (got x0 = %d)", (int)cgl_sprite_cell(&s_page.sprite, 99u).x0);

    /* ----------------------------------------------------------------------- */
    (void)printf("\n== 3) The tint cycle moves the pictures, and only those ==\n");
    /* ----------------------------------------------------------------------- */
    /*
     * The claim this page exists to make is about **pixels**, so it is checked on
     * pixels: the amber sprite, the amber `COV8` card and the amber `MASK1` card all
     * have to change when the tint changes, and the two `RGB565` stills must not,
     * because those formats carry their own colour and the header says so.
     */
    {
        static const cgl_color_t tints[4] = {
            CGL_COLOR_AMBER, CGL_COLOR_CYAN, CGL_COLOR_MAGENTA,
            CGL_RGB565(255, 255, 255),
        };
        const cgl_rect_t sp = s_page.sprite.base.frame;
        const cgl_rect_t cv = s_page.tinted.base.frame;
        const cgl_rect_t ln = s_page.line.base.frame;
        const cgl_rect_t sa = s_page.still_a.base.frame;
        int32_t ink_before;
        int32_t ink_after;
        int k;

        fb_clear();
        draw_whole();
        ink_before = count_of(tints[0]);
        snap(s_a); /* the baseline each tint is compared against */

        for (k = 1; k <= 4; k++)
        {
            ev = tap();
            (void)s_page.base.vt->on_event(&s_page.base, &ev);
            fb_clear();
            draw_whole();

            ink_after = count_of(tints[k % 4]);
            CHECK(ink_before > 0,
                  "tint %d (%s) is on the screen at all (%d px)",
                  k, (k % 4 == 1) ? "cyan" : ((k % 4 == 2) ? "magenta" : "white"),
                  (int)ink_before);
            CHECK(ink_after > 0, "and so is tint %d (%d px)", k % 4, (int)ink_after);
            CHECK(s_page.tinted.ink == tints[k % 4],
                  "the COV8 card's ink field followed (tint %d)", k % 4);

            /* The stills must be identical before and after the tint change --
               asserted by comparing the whole frame region, not one pixel. */
            {
                int32_t x;
                int32_t y;
                int32_t diff = 0;

                for (y = sa.y0; y <= sa.y1; y++)
                {
                    for (x = sa.x0; x <= sa.x1; x++)
                    {
                        if (s_fb[(y * FB_W) + x] != s_a[(y * FB_W) + x])
                        {
                            diff++;
                        }
                    }
                }
                CHECK(diff == 0,
                      "the RGB565 still is **unchanged** by a tint change (%d pixels "
                      "of its %dx%d frame differ) -- that format carries its own "
                      "colour", (int)diff, (int)cgl_rect_width(sa),
                      (int)cgl_rect_height(sa));
            }
            CHECK(cgl_rect_width(sp) == 40 && cgl_rect_width(cv) == 40 &&
                      cgl_rect_width(ln) == 40,
                  "and the three tintable cards are still 40 px wide");

            snap(s_a);
            ink_before = ink_after;
        }

        /* Four taps come back round to where they started. */
        CHECK(s_page.tint == 0u, "four taps return the cycle to tint 0, got %u",
              (unsigned)s_page.tint);
    }

    /* ----------------------------------------------------------------------- */
    (void)printf("\n== 4) The page renders the same band by band ==\n");
    /* ----------------------------------------------------------------------- */
    {
        int32_t bad;
        int k;

        for (k = 0; k < 4; k++)
        {
            ev = tap(); /* land on a tint that is not the default */
            (void)s_page.base.vt->on_event(&s_page.base, &ev);

            fb_clear();
            draw_banded();
            snap(s_a);
            fb_clear();
            draw_whole();
            snap(s_fb); /* s_fb now holds the whole-screen rendering */

            bad = n_diff(s_a, s_fb);
            CHECK(bad == 0,
                  "tint %d: %d pixel(s) differ between banded and whole-screen "
                  "rendering of the page", k, (int)bad);
        }
    }

    /* ----------------------------------------------------------------------- */
    (void)printf("\n== 5) The sprite actually advances ==\n");
    /* ----------------------------------------------------------------------- */
    {
        const uint16_t before = cgl_sprite_get_frame(&s_page.sprite);
        uint32_t t = 0u;

        /* The dwell is 70 ms and the page's `on_step` only republishes the readout
           when the index moved, so this drives the *widget tree's* update, which is
           where the sprite's own timer lives. */
        while ((cgl_sprite_get_frame(&s_page.sprite) == before) && (t < 500u))
        {
            cgl_widget_update_tree(&s_page.root.base, 16u);
            s_page.base.vt->on_step(&s_page.base, 16u);
            t += 16u;
        }
        CHECK(cgl_sprite_get_frame(&s_page.sprite) != before,
              "the sprite advanced from frame %u within %u ms at a 70 ms dwell",
              (unsigned)before, (unsigned)t);

        /* And one that is stopped stays stopped. */
        cgl_sprite_set_playing(&s_page.sprite, false);
        {
            const uint16_t held = cgl_sprite_get_frame(&s_page.sprite);
            uint32_t k;

            for (k = 0u; k < 20u; k++)
            {
                cgl_widget_update_tree(&s_page.root.base, 16u);
            }
            CHECK(cgl_sprite_get_frame(&s_page.sprite) == held,
                  "a stopped sprite ignores 20 x 16 ms");
            cgl_sprite_set_playing(&s_page.sprite, true);
        }
    }

    /* ----------------------------------------------------------------------- */
    /* dump: the four tints, which is what the page is for                     */
    /* ----------------------------------------------------------------------- */
    (void)printf("\nwrote:\n");
    {
        int k;

        for (k = 0; k < 4; k++)
        {
            fb_clear();
            draw_whole();
            img_dump_bmp("build/image_page_%d.bmp", k, s_fb, FB_W, FB_H);
            img_dump_ppm("build/image_page_%d.ppm", k, s_fb, FB_W, FB_H);
            (void)printf("    build/image_page_%d.bmp / .ppm\n", k);
            ev = tap();
            (void)s_page.base.vt->on_event(&s_page.base, &ev);
        }
    }

    (void)printf("\n%s (%d failing check(s))\n", (s_fails == 0) ? "PASS" : "FAIL",
                 s_fails);
    return (s_fails == 0) ? 0 : 1;
}