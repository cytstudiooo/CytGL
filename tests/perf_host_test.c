// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    perf_host_test.c
  * @brief   Where a frame's time actually goes -- a probe, not an assertion.
  *
  *  Why this file exists
  *  --------------------
  *  "The particle page is choppy" is a claim about numbers, and this project's
  *  answer to a claim about numbers is a measurement. A host cannot tell you the
  *  board's frame time (different core, different memory), but it can tell you two
  *  things exactly:
  *
  *    1. **how many pixels a frame pushes**. At 16 bit per pixel that is
  *       `px * 16 / f_spi` seconds on the panel bus, which is arithmetic, not an
  *       estimate -- and because the presenter pushes whole bands and only *damaged*
  *       ones, the number is the **damage extent** in disguise. On a bus-limited
  *       design the damage extent is the frame budget.
  *    2. **the relative cost of the rasterisers**, all measured on one host, with
  *       one compiler, in one run. "This painter costs 14x that one over the same
  *       rectangle" is a portable statement even though "8.2 ms" is not.
  *
  *  It is a `NOTEST` target (see tests/CMakeLists.txt) for the same reason
  *  `anim_frames` is: it asserts nothing, it prints a table.
  *
  *  What it is built to answer
  *  --------------------------
  *    A) **Which page damns the frame budget, and with what?** `measure_scene()`
  *       pushes a page through the real navigator -- transition and all -- and
  *       reports, per frame, the bands pushed, the pixels pushed, the bus time they
  *       must cost, and the host CPU the renderer spent. A page whose steady state
  *       pushes all 43 bands of a 320x172 panel every frame has spent the whole
  *       14.2 ms the bus needs at 62 MBits/s, before any rendering at all.
  *
  *    B) **Is that painter worth its price?** `bench_painter()` runs the very walk
  *       the presenter runs (a 320 x 4 canvas at each band, clipped to that band)
  *       for each painter the new pages use, so a radial ramp can be put next to a
  *       linear one **over the same rectangle**. That comparison is what the fix to
  *       the particle page's backdrop rests on.
  *
  *    C) **Which subtree owns the page's steady frame?** `fx_split()` hides one
  *       subtree at a time with `CGL_WF_VISIBLE` -- the flag the renderer itself
  *       honours -- and re-measures. Hiding a widget also removes its damage, so the
  *       `px/f` column moves too, and both columns together say who is guilty.
  *
  *  Build & run:
  *
  *      cmake -B build/host -DCYTGL_BUILD_TESTS=ON
  *      cmake --build build/host --target perf_probe
  *      ./build/host/perf_probe
  ******************************************************************************
  */
#include <stdio.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#else
#include <time.h>
#endif

#include <cytgl/cytgl_config.h>
#include <cytgl/cgl_display.h>
#include <cytgl/cgl_screen.h>
#include <cytgl/cgl_page.h>
#include <cytgl/cgl_canvas.h>
#include <cytgl/cgl_gradient.h>
#include <cytgl/cgl_blur.h>
#include <cytgl/cgl_widget.h>

#include "app_fx_config.h"
#include "app_page_showcase.h"
#include "app_page_gallery.h"
#include "app_page_fx.h"
#include "app_page_rigid.h"

/* -------------------------------------------------------------------------- */
/* The clock                                                                  */
/* -------------------------------------------------------------------------- */

#if defined(_WIN32)
static LARGE_INTEGER s_freq;
#endif

static double now_ms(void)
{
#if defined(_WIN32)
    LARGE_INTEGER c;

    QueryPerformanceCounter(&c);
    return ((double)c.QuadPart * 1000.0) / (double)s_freq.QuadPart;
#else
    struct timespec ts;

    (void)clock_gettime(CLOCK_MONOTONIC, &ts);
    return ((double)ts.tv_sec * 1000.0) + ((double)ts.tv_nsec / 1000000.0);
#endif
}

static double s_overhead; /**< one timing call, subtracted from every sample */
static bool s_trace;       /**< print every frame of the next transition */

/* -------------------------------------------------------------------------- */
/* The mock panel: counts what the framework pushed                           */
/* -------------------------------------------------------------------------- */

/**
 * A driver that measures instead of drawing.
 *
 * `write_pixels()` is called once per band with that band's scratch, so counting
 * its pixels is counting the bytes the panel's bus would shift out -- the DMA in
 * `board_lcd.c` moves one 16 bit frame per pixel, by configuration. The pixels are
 * deliberately **not** copied anywhere: that copy is the real driver's DMA, i.e. it
 * runs in parallel with the *next* band's rendering, so doing it here would charge
 * the renderer for the bus and hide the thing being measured.
 */
static uint32_t s_px_frame;
static uint32_t s_bands_frame;
static cgl_color_t s_sink; /**< keeps the sink honest against a smart compiler */

static int mock__init(void *ctx) { (void)ctx; return 0; }

static void mock__set_window(void *ctx, uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1)
{
    (void)ctx;
    (void)x0;
    (void)y0;
    (void)x1;
    (void)y1;
}

static void mock__write_pixels(void *ctx, const cgl_color_t *px, uint32_t count)
{
    (void)ctx;
    s_px_frame += count;
    s_bands_frame++;
    if (count != 0u)
    {
        s_sink = px[count - 1u];
    }
}

static void mock__wait_idle(void *ctx) { (void)ctx; }
static void mock__backlight(void *ctx, uint8_t p) { (void)ctx; (void)p; }

static const cgl_display_drv_t s_mock_drv = {
    "perf", mock__init, mock__set_window, mock__write_pixels, mock__wait_idle, mock__backlight,
    CGL_CFG_SCREEN_W, CGL_CFG_SCREEN_H,
};

/* -------------------------------------------------------------------------- */
/* The application, assembled the way the host tests assemble it              */
/* -------------------------------------------------------------------------- */

#define FRAME_MS 16u

/** The bus rate the SPI is configured for in this board's `.ioc`
    (SPI1 kernel clock 124 MHz, SPI_BAUDRATEPRESCALER_2 -> 62 MBits/s). The
    `board_lcd.c` comment that says 31 MBits/s is a leftover from an earlier
    `.ioc`; both numbers are printed where it matters. */
#define SPI_MBITS 62.0

static cgl_display_t s_display;
static cgl_screen_t s_screen;
static cgl_page_nav_t s_nav;
static app_links_t s_links;
static cgl_page_ctx_t s_ctx;

static app_page_showcase_t s_show;
static app_page_gallery_t s_gallery;
static app_page_fx_t s_fx;
static app_page_rigid_t s_rigid;

static int app_build(void)
{
    static const cgl_page_desc_t TABLE[4] = {
        { "showcase", (cgl_page_t *)&s_show, app_page_showcase_attach },
        { "gallery", (cgl_page_t *)&s_gallery, app_page_gallery_attach },
        { "fx", (cgl_page_t *)&s_fx, app_page_fx_attach },
        { "rigid", (cgl_page_t *)&s_rigid, app_page_rigid_attach },
    };

    if (cgl_display_init(&s_display, &s_mock_drv, NULL) != 0)
    {
        return -1;
    }
    cgl_page_nav_init(&s_nav, "pages",
                      cgl_rect(0, 0, (int16_t)(CGL_CFG_SCREEN_W - 1), (int16_t)(CGL_CFG_SCREEN_H - 1)));
    if (cgl_screen_init(&s_screen, &s_display, &s_nav) != 0)
    {
        return -1;
    }

    /* Only the pages this probe drives. A NULL link means "this build does not
       contain that page", which every page in the application already handles --
       that is what makes the build switches work. */
    s_links.menu = NULL; /* the probe starts at the showcase, not at the menu */
    s_links.showcase = &s_show;
    s_links.gallery = &s_gallery;
    s_links.fx = &s_fx;
    s_links.rigid = &s_rigid;
    s_links.clock = NULL;
    s_links.smash = NULL;
    s_links.bullet = NULL;
    s_links.info = NULL;
    s_links.flip = NULL;

    s_ctx.screen = &s_screen;
    s_ctx.nav = &s_nav;
    s_ctx.app = &s_links;

    (void)cgl_page_register(TABLE, 4u, &s_ctx);
    (void)cgl_page_nav_reset(&s_nav, &s_show.base);
    return 0;
}

/* -------------------------------------------------------------------------- */
/* One frame, and the accounting around it                                    */
/* -------------------------------------------------------------------------- */

typedef struct
{
    uint32_t bands;
    uint32_t px;
    double cpu_ms;
    bool ok;
} sample_t;

/** One frame through the whole pipeline: input, navigation, fixed step, present. */
static sample_t frame_once(void)
{
    sample_t s;
    double t0;
    double t1;

    s_px_frame = 0u;
    s_bands_frame = 0u;
    t0 = now_ms();
    cgl_screen_frame(&s_screen, FRAME_MS);
    t1 = now_ms();

    s.bands = s_bands_frame;
    s.px = s_px_frame;
    s.cpu_ms = (t1 - t0) - s_overhead;
    s.ok = true;
    return s;
}

/** The panel bus's floor for `px` pixels: the one column here that is exact. */
static double spi_ms(uint32_t px, double mbits)
{
    return ((double)px * 16.0) / (mbits * 1e6) * 1000.0;
}

typedef struct
{
    int frames;
    uint32_t px;     /**< mean pixels per frame  */
    uint32_t bands;  /**< mean bands per frame   */
    double cpu;      /**< mean host ms per frame */
    double worst;    /**< worst host ms of the run */
} run_t;

static void run_reset(run_t *r)
{
    memset(r, 0, sizeof(*r));
}

static void run_add(run_t *r, const sample_t *s)
{
    r->frames++;
    r->px += s->px;
    r->bands += s->bands;
    r->cpu += s->cpu_ms;
    if (s->cpu_ms > r->worst)
    {
        r->worst = s->cpu_ms;
    }
}

static void run_finish(run_t *r)
{
    if (r->frames != 0)
    {
        r->px /= (uint32_t)r->frames;
        r->bands /= (uint32_t)r->frames;
        r->cpu /= (double)r->frames;
    }
}

/**
 * Run the frames of a navigation that has just been requested.
 *
 * `cgl_page_nav_request()` only *registers the intent*: the navigator commits it and
 * starts the transition inside the next frame, so `cgl_page_nav_busy()` is still
 * false at the moment of the request. A loop that waits for `busy` to become *true*
 * (rather than running one frame first and then waiting for it to go false) measures
 * zero frames and quietly reports a transition that costs nothing -- which is exactly
 * what the first version of this probe did.
 */
static void run_transition(run_t *r)
{
    int guard = 0;
    sample_t s = frame_once();

    run_add(r, &s);
    while (cgl_page_nav_busy(&s_nav) && (guard++ < 400))
    {
        s = frame_once();
        run_add(r, &s);
        if (s_trace)
        {
            (void)printf("      frame %2d: bands %2u  px %6u  cpu %8.3f  trans %2u fade %u warp %d\n",
                         guard, (unsigned)s.bands, (unsigned)s.px, s.cpu_ms,
                         (unsigned)s_nav.trans.trans, (unsigned)s_nav.trans.fade,
                         (cgl_page_nav_warp(&s_nav) != NULL) ? 1 : 0);
        }
    }
    run_finish(r);
}

/* -------------------------------------------------------------------------- */
/* A) scenes: push a page, measure the transition, then the steady state       */
/* -------------------------------------------------------------------------- */

typedef struct
{
    const char *name;
    const char *trans;
    run_t tram; /**< the frames the transition took */
    run_t steady;
} scene_t;

/**
 * The composed transition the showcase submenu declares for opening a demo
 * (slide **and** fade) -- the case that is only expressible with a descriptor, and
 * the one the user sees on the way into the particle page.
 */
static const cgl_page_trans_spec_t COMPOSED = {
    .trans = (uint8_t)CGL_TRANS_SLIDE_LEFT,
    .fade = (uint8_t)CGL_FADE_THROUGH,
    .ease = (uint8_t)CGL_EASE_OUT_CUBIC,
    .dur_ms = 260u,
};

static scene_t measure_scene(const char *name, cgl_page_t *target, const char *trans,
                             const cgl_page_trans_spec_t *spec, int steady_frames)
{
    scene_t sc;
    int i;

    memset(&sc, 0, sizeof(sc));
    sc.name = name;
    sc.trans = trans;

    /* (0) a known state: the showcase page, with the whole screen already painted */
    (void)cgl_page_nav_reset(&s_nav, &s_show.base);
    (void)frame_once();
    (void)frame_once();

    /* (1) the transition in */
    if (spec != NULL)
    {
        (void)cgl_page_nav_request_spec(&s_nav, CGL_NAV_PUSH, target, spec, NULL);
    }
    else
    {
        (void)cgl_page_nav_request(&s_nav, CGL_NAV_PUSH, target, CGL_TRANS_SLIDE_LEFT, NULL);
    }
    run_reset(&sc.tram);
    run_transition(&sc.tram);

    /* (2) the steady state. The first two frames are dropped: the frame that
           finishes the push still carries the whole-screen damage from (1). */
    (void)frame_once();
    (void)frame_once();
    run_reset(&sc.steady);
    for (i = 0; i < steady_frames; i++)
    {
        sample_t s = frame_once();

        run_add(&sc.steady, &s);
    }
    run_finish(&sc.steady);

    /* (3) back out, and measure the leave transition too: "entering and leaving are
           both choppy" has to be checkable in both directions. */
    (void)cgl_page_nav_back(&s_nav);
    run_transition(&sc.tram);

    return sc;
}

/**
 * The steady state of one page, with no navigation at all: reset straight onto it
 * and measure. This is the baseline every other row is read against.
 */
static run_t measure_steady(cgl_page_t *page, int frames)
{
    run_t r;
    int i;

    (void)cgl_page_nav_reset(&s_nav, page);
    (void)frame_once();
    (void)frame_once();
    run_reset(&r);
    for (i = 0; i < frames; i++)
    {
        sample_t s = frame_once();

        run_add(&r, &s);
    }
    run_finish(&r);
    return r;
}

static void print_scene(const scene_t *s)
{
    (void)printf("%-19s %-9s | %5.1f | %4u | %6u | %6.2f | %6.2f | %6u | %6.2f\n",
                 s->name, s->trans,
                 (double)s->tram.frames / 2.0, /* in + out */
                 (unsigned)s->tram.bands, (unsigned)s->tram.px, s->tram.cpu, s->tram.worst,
                 (unsigned)s->steady.px, s->steady.cpu);
}

/* -------------------------------------------------------------------------- */
/* B) painters, one whole screen each                                         */
/* -------------------------------------------------------------------------- */

static cgl_color_t s_band_px[CGL_CFG_SCREEN_W * CGL_CFG_BAND_H];

typedef void (*painter_fn)(cgl_canvas_t *c);

/**
 * Time one painter over **one whole screen**, band by band.
 *
 * This is the presenter's own loop (`cgl_display_present()`): a 320 x BAND canvas
 * at each band's origin, clipped to that band. A painter that walks whole rows is
 * charged for the rows it really walks, and one that ignores the band is charged for
 * its full shape once per band -- which is the mistake this section exists to catch.
 */
static double bench_painter(painter_fn fn, int reps)
{
    double t0;
    double t1;
    int r;

    t0 = now_ms();
    for (r = 0; r < reps; r++)
    {
        int16_t y;

        for (y = 0; y < (int16_t)CGL_CFG_SCREEN_H; y = (int16_t)(y + CGL_CFG_BAND_H))
        {
            cgl_canvas_t c;

            cgl_canvas_init(&c, s_band_px, (int16_t)CGL_CFG_SCREEN_W, (int16_t)CGL_CFG_BAND_H, y);
            cgl_canvas_set_clip(&c, cgl_rect(0, y, (int16_t)(CGL_CFG_SCREEN_W - 1),
                                            (int16_t)(y + CGL_CFG_BAND_H - 1)));
            fn(&c);
        }
    }
    t1 = now_ms();
    return ((t1 - t0) - s_overhead) / (double)reps;
}

/**
 * How many pixels of one whole screen the painter really wrote.
 *
 * A timing with no witness is how a painter that draws nothing gets mistaken for a
 * fast one: the band buffer is filled with a sentinel before every band and the
 * survivors are counted afterwards, so "0 painted" can never be read as "cheap".
 */
static uint32_t count_painted(painter_fn fn)
{
    uint32_t painted = 0u;
    int16_t y;

    for (y = 0; y < (int16_t)CGL_CFG_SCREEN_H; y = (int16_t)(y + CGL_CFG_BAND_H))
    {
        cgl_canvas_t c;
        int32_t i;

        for (i = 0; i < (int32_t)(CGL_CFG_SCREEN_W * CGL_CFG_BAND_H); i++)
        {
            s_band_px[i] = (cgl_color_t)0xBEEFu;
        }
        cgl_canvas_init(&c, s_band_px, (int16_t)CGL_CFG_SCREEN_W, (int16_t)CGL_CFG_BAND_H, y);
        cgl_canvas_set_clip(&c, cgl_rect(0, y, (int16_t)(CGL_CFG_SCREEN_W - 1),
                                        (int16_t)(y + CGL_CFG_BAND_H - 1)));
        fn(&c);
        for (i = 0; i < (int32_t)(CGL_CFG_SCREEN_W * CGL_CFG_BAND_H); i++)
        {
            if (s_band_px[i] != (cgl_color_t)0xBEEFu)
            {
                painted++;
            }
        }
    }
    return painted;
}

/* --- the suction warp the navigator installs on its default POP ------------
 *
 * "The exit animation is choppy too" needs its own measurement, because the exit is
 * not the slide+fade the page was *opened* with: a POP uses the navigator's per-action
 * default, and on this build that is a **suction** -- a warp, i.e. the class of
 * transition that reprojects the page instead of translating it. A warp changes how
 * every rasteriser is allowed to bound its walk, so the same painter can cost 10x or
 * 100x more under it. The descriptor below is the navigator's own
 * (`nav__warp_setup()` in cgl_page.c) at mid-flight.
 * ------------------------------------------------------------------------- */
static bool s_warp_on;
static cgl_warp_t s_warp;

static void arm_warp(cgl_canvas_t *c)
{
    if (s_warp_on)
    {
        cgl_canvas_set_warp(c, &s_warp);
        cgl_canvas_set_src_clip(c, cgl_rect(0, 0, (int16_t)(CGL_CFG_SCREEN_W - 1),
                                           (int16_t)(CGL_CFG_SCREEN_H - 1)));
    }
}

/* The rectangle and the ramp the fx page's backdrop uses (FX_X/FX_Y/FX_W/FX_H). */
#define FX_X 4
#define FX_Y 22
#define FX_W (CGL_CFG_SCREEN_W - 8)
#define FX_H (CGL_CFG_SCREEN_H - FX_Y - 2)
#define FX_FIRE_Y 150


static void paint__flat(cgl_canvas_t *c)
{
    arm_warp(c);
    cgl_canvas_fill_rect(c, cgl_rect_wh(FX_X, FX_Y, FX_W, FX_H), CGL_RGB565(16, 20, 40));
}

static void paint__ramp_v(cgl_canvas_t *c)
{
    arm_warp(c);
    cgl_canvas_fill_rect_gradient_stops(c, cgl_rect_wh(FX_X, FX_Y, FX_W, FX_H), &s_fx.sky);
}

static void paint__ramp_radial(cgl_canvas_t *c)
{
    arm_warp(c);
    /* As shipped: centred on the flame's base, radius 150 -- a disc that covers the
       whole viewport, sampled per pixel. */
    cgl_canvas_disc_gradient_stops(c, 160, FX_FIRE_Y, FX_FIRE_Y, &s_fx.sky);
}

static void paint__finger(cgl_canvas_t *c)
{
    arm_warp(c);
    cgl_canvas_disc_soft(c, 60, 120, 7, 6u, CGL_COLOR_CREAM, 190u);
}

static void paint__card_radial(cgl_canvas_t *c)
{
    arm_warp(c);
    /* The gallery card in mode 3: a radial ramp (r=22) plus two haloes, inside a
       169 x 50 card -- the same primitive over a fraction of the area. */
    cgl_canvas_disc_gradient(c, 232, 47, 22, CGL_COLOR_CREAM, CGL_RGB565(40, 20, 90));
    cgl_canvas_disc_soft(c, 168, 36, 10, 8u, CGL_COLOR_AMBER, 200u);
    cgl_canvas_disc_soft(c, 316, 36, 10, 8u, CGL_RGB565(60, 200, 255), 200u);
}

static void paint__fade(cgl_canvas_t *c)
{
    arm_warp(c);
    /* The transition's fade channel: `fade__draw()` blends the whole screen from
       `CGL_CFG_BG_COLOR` at the eased opacity, every frame of a FADE_THROUGH. */
    cgl_canvas_fill_rect_blend_q8(c, cgl_rect(0, 0, (int16_t)(CGL_CFG_SCREEN_W - 1),
                                             (int16_t)(CGL_CFG_SCREEN_H - 1)),
                                  CGL_CFG_BG_COLOR, 128u);
}

/**
 * Point the painter benchmarks at the **page's own** ramp.
 *
 * Reading `s_fx.sky` instead of building a lookalike is the difference between "this
 * ramp costs that much" and "a ramp that happens to look like the page's costs that
 * much": `fx__create()` is what fills it (and only when the page is created, which the
 * scenes in section A have already done).
 */
static void init_ramps(void)
{
    if (s_fx.sky.count != 0u)
    {
        return; /* section A already opened the page, so the ramp is the page's */
    }
    (void)cgl_page_nav_reset(&s_nav, &s_fx.base);
    (void)frame_once();
    (void)frame_once();
}

static void bench_table(void)
{
    static const struct
    {
        const char *what;
        painter_fn fn;
        int reps;
    } ROWS[] = {
        { "fill_rect (a flat backdrop: the floor)", paint__flat, 400 },
        { "fill_rect_gradient_stops (vertical)", paint__ramp_v, 400 },
        { "disc_gradient_stops (radial r=150, as shipped)", paint__ramp_radial, 40 },
        { "disc_soft (the finger, r=7 feather 6)", paint__finger, 2000 },
        { "disc_gradient + 2 haloes (the gallery card)", paint__card_radial, 200 },
        { "fill_rect_blend_q8 (the fade, 50 %)", paint__fade, 200 },
    };
    double base = bench_painter(paint__flat, 400);
    size_t i;

    (void)printf("%-48s %9s %9s %10s\n", "painter (one whole screen, 43 bands)", "painted",
                 "ms", "vs flat");
    (void)printf("-------------------------------------------------------- --------- --------- ----------\n");
    for (i = 0u; i < (sizeof(ROWS) / sizeof(ROWS[0])); i++)
    {
        double ms = bench_painter(ROWS[i].fn, ROWS[i].reps);

        (void)printf("%-48s %9u %9.4f %9.2fx\n", ROWS[i].what, (unsigned)count_painted(ROWS[i].fn),
                     ms, ms / base);
    }
    (void)printf("  (the page's own sky ramp: %u stops, dir=%u)\n",
                 (unsigned)s_fx.sky.count, (unsigned)s_fx.sky.dir);

    /* --- the same painters, under the navigator's suction warp ------------- */
    s_warp.src_y0 = 0;
    s_warp.src_h = (int16_t)CGL_CFG_SCREEN_H;
    s_warp.cx = (int16_t)(CGL_CFG_SCREEN_W / 2);
    s_warp.tx = s_warp.cx;
    s_warp.ty = (int16_t)(CGL_CFG_SCREEN_H + 40);
    s_warp.progress_q8 = 128u; /* mid-flight: the expensive half */
    s_warp.narrow_q8 = (uint16_t)CGL_CFG_GENIE_NARROW_Q8;
    s_warp.s_amp_q8 = 0u;
    s_warp.row_step_q8 =
        (uint16_t)((((uint32_t)256u * 256u) + ((uint32_t)CGL_CFG_SCREEN_H / 2u)) /
                   (uint32_t)CGL_CFG_SCREEN_H);
    s_warp_on = true;
    (void)printf("\n== B2) the same painters under the POP default (a suction warp, p=0.5) ==\n");
    (void)printf("%-48s %9s %9s %10s\n", "painter (one whole screen, 43 bands)", "painted",
                 "ms", "vs flat");
    (void)printf("-------------------------------------------------------- --------- --------- ----------\n");
    {
        double wbase = bench_painter(paint__flat, 100);

        for (i = 0u; i < (sizeof(ROWS) / sizeof(ROWS[0])); i++)
        {
            double ms = bench_painter(ROWS[i].fn, (ROWS[i].reps >= 400) ? 100 : ROWS[i].reps);

            (void)printf("%-48s %9u %9.4f %9.2fx\n", ROWS[i].what,
                         (unsigned)count_painted(ROWS[i].fn), ms, ms / wbase);
        }
    }
    s_warp_on = false;
    (void)printf("\n  A full 320x172 frame is %.2f ms on the panel bus at %.0f MBits/s.\n",
                 spi_ms((uint32_t)CGL_CFG_SCREEN_W * CGL_CFG_SCREEN_H, SPI_MBITS), SPI_MBITS);
    (void)printf("  Compare every number above against that, not against each other.\n");
}

/* -------------------------------------------------------------------------- */
/* D) a page drawn *mid-slide*: the transition's inner loop                    */
/* -------------------------------------------------------------------------- */

/**
 * Time one **page tree**, one whole screen, with or without a slide offset.
 *
 * This is the loop a transition actually runs: `nav__layout()` sets
 * `cgl_widget_set_offset()` on the root of each page, and the tree walker adds that
 * offset to the canvas pan on entry. It is the same widget tree, the same canvas,
 * the same clip -- the only difference from section B is the pan, which decides
 * whether the rasterisers may take their row-pointer fast paths or must map every
 * pixel.
 *
 * A transition draws **two** of these per frame (the departing page and the arriving
 * one) on top of the fade mask, which is why this number, doubled, is the transition.
 */
static double bench_tree(cgl_widget_t *root, int16_t offset_x, int reps)
{
    double t0;
    double t1;
    int r;

    cgl_widget_set_offset(root, offset_x, 0);
    t0 = now_ms();
    for (r = 0; r < reps; r++)
    {
        int16_t y;

        for (y = 0; y < (int16_t)CGL_CFG_SCREEN_H; y = (int16_t)(y + CGL_CFG_BAND_H))
        {
            cgl_canvas_t c;

            cgl_canvas_init(&c, s_band_px, (int16_t)CGL_CFG_SCREEN_W, (int16_t)CGL_CFG_BAND_H, y);
            cgl_canvas_set_clip(&c, cgl_rect(0, y, (int16_t)(CGL_CFG_SCREEN_W - 1),
                                            (int16_t)(y + CGL_CFG_BAND_H - 1)));
            cgl_widget_draw_tree(root, &c);
        }
    }
    t1 = now_ms();
    return ((t1 - t0) - s_overhead) / (double)reps;
}

static void tree_table(void)
{
    static const struct
    {
        const char *what;
        cgl_widget_t *root;
    } PAGES[] = {
        { "showcase (a list + chrome)", NULL }, /* filled in below */
        { "gallery (widgets + painters)", NULL },
        { "fx (particles)", NULL },
        { "rigid (physics)", NULL },
    };
    size_t i;

    (void)printf("%-32s %12s %12s %8s\n", "page tree, one whole screen", "still ms", "slid ms",
                 "ratio");
    (void)printf("-------------------------------- ------------ ------------ --------\n");
    {
        cgl_widget_t *roots[4];

        roots[0] = &s_show.root.base;
        roots[1] = &s_gallery.root.base;
        roots[2] = &s_fx.root.base;
        roots[3] = &s_rigid.root.base;
        for (i = 0u; i < 4u; i++)
        {
            double still;
            double slid;

            /* * A page's widget tree only exists while the page is **on the stack**:
               `nav__finish()` is what tears it down when the page is popped (its
               `on_destroy`), so drawing a popped page's root paints an empty tree and
               cheerfully reports a very fast zero. Resetting the navigator straight
               onto the page under test is what makes this row mean "this page". */
            (void)cgl_page_nav_reset(&s_nav, (i == 0u) ? &s_show.base
                                         : (i == 1u) ? &s_gallery.base
                                         : (i == 2u) ? &s_fx.base : &s_rigid.base);
            (void)frame_once();
            (void)frame_once();

            still = bench_tree(roots[i], 0, 20);
            slid = bench_tree(roots[i], 160, 20);

            (void)printf("%-32s %12.4f %12.4f %7.1fx\n", PAGES[i].what, still, slid,
                         (still > 0.0) ? (slid / still) : 0.0);
            cgl_widget_set_offset(roots[i], 0, 0);
        }
    }
    (void)printf("  (each page must be created first: section A opened all four.)\n");
}

/* -------------------------------------------------------------------------- */
/* C) the particle page's steady frame, split by subtree                      */
/* -------------------------------------------------------------------------- */

/** Show or hide one widget and repaint the viewport, so the numbers move with it. */
static void fx_show(cgl_widget_t *w, bool visible)
{
    if (visible)
    {
        w->flags |= CGL_WF_VISIBLE;
    }
    else
    {
        w->flags &= (uint16_t)~CGL_WF_VISIBLE;
    }
    cgl_widget_invalidate_rect(cgl_rect(FX_X, FX_Y, (int16_t)(FX_X + FX_W - 1),
                                        (int16_t)(CGL_CFG_SCREEN_H - 1)));
}

static void fx_split(void)
{
    static const struct
    {
        const char *what;
        bool backdrop;
        bool layers;
    } VARIANTS[] = {
        { "as shipped", true, true },
        { "without the emitter layers", true, false },
        { "without the backdrop", false, true },
        { "chrome only (both hidden)", false, false },
    };
    size_t v;

    (void)printf("%-32s %8s %8s %9s %9s\n", "particle page, steady frame", "bands/f", "px/f",
                 "cpu/f ms", "spi/f ms");
    (void)printf("-------------------------------- -------- -------- --------- ---------\n");

    for (v = 0u; v < (sizeof(VARIANTS) / sizeof(VARIANTS[0])); v++)
    {
        run_t r;
        int i;

        (void)cgl_page_nav_reset(&s_nav, &s_fx.base);
        (void)frame_once();
        (void)frame_once();

        fx_show(&s_fx.backdrop, VARIANTS[v].backdrop);
        fx_show(&s_fx.fire_layer.base, VARIANTS[v].layers);
        fx_show(&s_fx.spark_layer.base, VARIANTS[v].layers);
        fx_show(&s_fx.burst_layer.base, VARIANTS[v].layers);
        (void)frame_once();
        (void)frame_once();

        run_reset(&r);
        for (i = 0; i < 120; i++)
        {
            sample_t s = frame_once();

            run_add(&r, &s);
        }
        run_finish(&r);
        (void)printf("%-32s %8u %8u %9.3f %9.2f\n", VARIANTS[v].what,
                     (unsigned)r.bands, (unsigned)r.px, r.cpu, spi_ms(r.px, SPI_MBITS));
    }

    /* Put the page back the way it ships: a subtler bug than any of the numbers
       above would be for section D to measure a page this section left gutted. */
    fx_show(&s_fx.backdrop, true);
    fx_show(&s_fx.fire_layer.base, true);
    fx_show(&s_fx.spark_layer.base, true);
    fx_show(&s_fx.burst_layer.base, true);
}

/* -------------------------------------------------------------------------- */
/* main                                                                       */
/* -------------------------------------------------------------------------- */

int main(void)
{
#if defined(_WIN32)
    QueryPerformanceFrequency(&s_freq);
#endif
    {
        double t0 = now_ms();

        s_overhead = now_ms() - t0;
    }

    if (app_build() != 0)
    {
        (void)printf("perf_probe: cannot build the application\n");
        return 1;
    }

    (void)printf("\nCytGL frame-cost probe -- APP_FX_SHOWCASE=%d, %dx%d panel, BAND_H=%d, step %d ms\n",
                 (int)APP_FX_SHOWCASE, (int)CGL_CFG_SCREEN_W, (int)CGL_CFG_SCREEN_H,
                 (int)CGL_CFG_BAND_H, (int)CGL_CFG_CLOCK_STEP_MS);
    (void)printf("timer overhead %.4f ms/sample; bus assumed %.0f MBits/s (SPI1, .ioc)\n",
                 s_overhead, SPI_MBITS);

    (void)printf("\n== A) pages, pushed through the real navigator ==\n");
    (void)printf("%-19s %-9s | %5s | %4s | %6s | %6s | %6s | %6s | %6s\n",
                 "scene", "transition", "fr", "bd/f", "px/f", "cpu/f", "worst", "px/f", "cpu/f");
    (void)printf("%-19s %-9s | %5s | %4s | %6s | %6s | %6s | %6s | %6s\n",
                 "", "", "in+out", "", "transition", "", "", "steady", "");
    (void)printf("-------------------- ----------+-------+------+--------+--------+--------+--------+-------\n");
    {
        scene_t s;

        s = measure_scene("showcase -> gallery", &s_gallery.base, "slide", NULL, 120);
        print_scene(&s);
        s_trace = true;
        s = measure_scene("showcase -> fx", &s_fx.base, "slide+fade", &COMPOSED, 120);
        s_trace = false;
        print_scene(&s);
        s = measure_scene("showcase -> rigid", &s_rigid.base, "slide", NULL, 120);
        print_scene(&s);
        {
            run_t base = measure_steady(&s_show.base, 30);

            (void)printf("%-19s %-9s | %5s | %4u | %6s | %6s | %6s | %6u | %6.2f\n",
                         "showcase (baseline)", "-", "-",
                         (unsigned)base.bands, "-", "-", "-", (unsigned)base.px, base.cpu);
        }
    }
    (void)printf("\n  px/f = pixels pushed that frame; spi/f = what they cost on the bus (exact).\n");
    (void)printf("  cpu/f = host milliseconds of rendering, so compare it *within* this table.\n");
    (void)printf("  43 bands/f = the whole screen was damaged -- there is no headroom left.\n");

    init_ramps();
    (void)printf("\n== B) painters, one whole screen each ==\n");
    bench_table();

    (void)printf("\n== C) the particle page's steady frame, split by subtree ==\n");
    fx_split();

    (void)printf("\n== D) a page drawn mid-slide (the transition's inner loop) ==\n");
    tree_table();

    (void)printf("\n");
    return 0;
}
