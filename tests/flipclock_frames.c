// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    flipclock_frames.c
  * @brief   Render the split-flap clock page to PPM/BMP snapshots (host only).
  *
  *  Same mock-panel trick as `clock_frames.c` / `bullet_frames.c`, for the flip
  *  clock: it drives **real frames** through the **real page** (the real band
  *  walker, the real damage tracking, the real fixed-step turn) and dumps the
  *  moments of a flip, so the animation can be looked at without hardware.
  *
  *      flipclock_frames [outdir]        default "build"
  *
  *  Snapshots: the entrance (all six turning), one digit turning step by step
  *  (`cos` = 256, ~181, 0, ~-181, -256), the two-digit rollover at :09 -> :10, a
  *  whole-display flip, and one still frame at 23:59:59 -- plus, in a 12 hour build
  *  (`-DFLIP_HOUR_MODE=FLIP_HOUR_12`), one evening reading with its AM/PM indicator.
  *
  *  A picture cannot assert geometry and this file does not try to: the geometry,
  *  the angle -> cosine map and the state machine live in `flipclock_host_test.c`.
  *  What this file answers is "does a turning card look like a card turning".
  ******************************************************************************
  */
#include <stdio.h>
#include <string.h>

#include <cytgl/cgl_display.h>
#include <cytgl/cgl_screen.h>
#include <cytgl/cgl_page.h>

#include "app_page_flipclock.h"
#include "test_image_out.h"

static cgl_color_t s_framebuffer[CGL_CFG_SCREEN_W * CGL_CFG_SCREEN_H];
static uint16_t s_row;
static uint16_t s_col;

static int mock__init(void *ctx) { (void)ctx; return 0; }

static void mock__set_window(void *ctx, uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    (void)ctx;
    (void)x1;
    (void)y1;
    s_col = x0;
    s_row = y0;
}

static void mock__write_pixels(void *ctx, const cgl_color_t *px, uint32_t count)
{
    uint32_t i;

    (void)ctx;
    for (i = 0u; i < count; i++)
    {
        if ((s_row < CGL_CFG_SCREEN_H) && (s_col < CGL_CFG_SCREEN_W))
        {
            s_framebuffer[((uint32_t)s_row * CGL_CFG_SCREEN_W) + s_col] = px[i];
        }
        s_col++;
        if (s_col >= CGL_CFG_SCREEN_W)
        {
            s_col = 0u;
            s_row++;
        }
    }
}

static void mock__wait_idle(void *ctx) { (void)ctx; }
static void mock__backlight(void *ctx, uint8_t p) { (void)ctx; (void)p; }

static const cgl_display_drv_t s_mock_drv = {
    "mock", mock__init, mock__set_window, mock__write_pixels, mock__wait_idle, mock__backlight,
    CGL_CFG_SCREEN_W, CGL_CFG_SCREEN_H,
};

static cgl_display_t s_display;
static cgl_screen_t s_screen;
static cgl_page_nav_t s_nav;
static app_page_flipclock_t s_flip;
static app_links_t s_links;
static cgl_page_ctx_t s_ctx;

static int s_shot;
static const char *s_dir = "build";

/** The cell whose turn this dump is about, for the line of text next to the file. */
static uint8_t s_cell;

static void dump(const char *tag)
{
    char path[256];
    uint8_t h;
    uint8_t m;
    uint8_t s;

    app_page_flipclock_now(&s_flip, &h, &m, &s);

    (void)snprintf(path, sizeof(path), "%s/flip%02d.ppm", s_dir, s_shot);
    img_dump_ppm(path, s_shot, s_framebuffer, CGL_CFG_SCREEN_W, CGL_CFG_SCREEN_H);
    (void)snprintf(path, sizeof(path), "%s/flip%02d.bmp", s_dir, s_shot);
    img_dump_bmp(path, s_shot, s_framebuffer, CGL_CFG_SCREEN_W, CGL_CFG_SCREEN_H);

    (void)printf("  flip%02d  %02u:%02u:%02u  %-7s cell %u step %2u/%u  %3u deg  cos %4d  %s\n", s_shot,
                 (unsigned)h, (unsigned)m, (unsigned)s, s_flip.mode.text, (unsigned)s_cell,
                 (unsigned)app_page_flipclock_turn_step(&s_flip, s_cell), (unsigned)FLIP_STEPS,
                 (unsigned)app_page_flipclock_turn_deg(
                     app_page_flipclock_turn_step(&s_flip, s_cell)),
                 (int)app_page_flipclock_turn_cos(app_page_flipclock_turn_step(&s_flip, s_cell)),
                 tag);
    s_shot++;
}

/** Drive n frames at the firmware cadence (16 ms, CGL_CFG_CLOCK_STEP_MS). */
static void run(int n)
{
    int i;

    for (i = 0; i < n; i++)
    {
        cgl_screen_frame(&s_screen, CGL_CFG_CLOCK_STEP_MS);
    }
}

/** Run until cell `cell` has reached `step` of its turn (guarded). */
static void run_to_step(uint8_t cell, uint8_t step)
{
    int guard;

    s_cell = cell;
    for (guard = 0; guard < 400; guard++)
    {
        if (app_page_flipclock_turning(&s_flip, cell) &&
            (app_page_flipclock_turn_step(&s_flip, cell) >= step))
        {
            return;
        }
        cgl_screen_frame(&s_screen, CGL_CFG_CLOCK_STEP_MS);
    }
}

int main(int argc, char **argv)
{
    if (argc > 1)
    {
        s_dir = argv[1];
    }

    if (cgl_display_init(&s_display, &s_mock_drv, NULL) != 0)
    {
        return 1;
    }
    cgl_page_nav_init(&s_nav, "flipframes",
                      cgl_rect(0, 0, (int16_t)(CGL_CFG_SCREEN_W - 1),
                               (int16_t)(CGL_CFG_SCREEN_H - 1)));

    s_links.smash = NULL;
    s_links.bullet = NULL;
    s_links.info = NULL;
    s_links.menu = NULL;
    s_links.clock = NULL;
    s_links.flip = &s_flip;
    s_ctx.screen = &s_screen;
    s_ctx.nav = &s_nav;
    s_ctx.app = &s_links;

    app_page_flipclock_attach(&s_flip.base, &s_ctx);
    if (cgl_screen_init(&s_screen, &s_display, &s_nav) != 0)
    {
        return 1;
    }
    /* Anchor at 10:09:00 before the first frame: the request is parked and the
       first frame, which is where the anchor instant exists, applies it. */
    app_page_flipclock_set_time(&s_flip, 10u, 9u, 0u);
    (void)cgl_page_nav_reset(&s_nav, &s_flip.base);
    cgl_screen_frame(&s_screen, 0u);

    /* --- the entrance: six cards turning at once --------------------------
     * The steps are chosen so that the four snapshots are the four *angles* a
     * reader wants to see -- 45, 90 and 135 degrees -- rather than equal slices of
     * the step count: the curve is eased (IN_OUT_QUAD), so step 7 of 30 is only 20
     * degrees and a "quarter of the way" label on it would be a lie.
     * -------------------------------------------------------------------- */
    run_to_step(0u, 0u);
    dump("the entrance: every digit starts its turn together (0 deg)");
    run_to_step(0u, 10u);
    dump("entrance, a quarter of the turn (45 deg): the top halves are folding");
    run_to_step(0u, 15u);
    dump("entrance, edge-on (90 deg): the fold is a line on the hinge");
    run_to_step(0u, 19u);
    dump("entrance, three quarters (135 deg): the bottom halves are landing");
    run_to_step(0u, FLIP_STEPS - 1u);
    dump("entrance landed (180 deg)");
    run(2);
    dump("at rest: nothing is damaged, the page costs nothing");

    /* --- one digit, step by step ------------------------------------------- */
    app_page_flipclock_set_time(&s_flip, 10u, 9u, 0u);
    run(4);
    run_to_step(5u, 0u); /* the seconds unit starts its turn at :01 */
    dump("the seconds unit starts: 10:09:00 -> :01");
    run_to_step(5u, 10u);
    dump("the departing top half has folded a quarter of the way");
    run_to_step(5u, 15u);
    dump("edge-on: the fold is a line on the hinge");
    run_to_step(5u, 19u);
    dump("the arriving bottom half has landed three quarters of the way");
    run_to_step(5u, FLIP_STEPS - 1u);
    dump("landed on the new digit");

    /* --- a two-digit rollover: :09 -> :10 ---------------------------------- */
    app_page_flipclock_set_time(&s_flip, 10u, 9u, 9u);
    run(4);
    run_to_step(4u, 11u);
    dump(":09 -> :10: the tens of seconds turns with the units");

    /* --- a whole display flip (what the short press does) ------------------ */
    app_page_flipclock_set_time(&s_flip, 23u, 59u, 59u);
    run(4);
    app_page_flipclock_flip_all(&s_flip);
    run_to_step(0u, 11u);
    dump("23:59:59, all six turning: the whole display in mid-air");

    /* --- a still frame at the end of the day ------------------------------- */
    app_page_flipclock_set_time(&s_flip, 23u, 59u, 59u);
    run(40);
    s_cell = 0u;
    dump("23:59:59 at rest");

#if FLIP_HOUR_MODE == FLIP_HOUR_12
    app_page_flipclock_set_time(&s_flip, 18u, 30u, 5u);
    run(40);
    dump("18:30 (12 hour mode: 6:30 PM)");
#endif

    (void)printf("\nwrote %d flip clock snapshots to %s/ (flip00.ppm ... flip%02d.bmp)\n", s_shot,
                 s_dir, s_shot - 1);
    return 0;
}
