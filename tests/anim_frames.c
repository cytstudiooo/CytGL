// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    anim_frames.c
  * @brief   Record a run of **consecutive** frames of the demo pages as PPM, so a
  *          GIF can be assembled from them (host only).
  *
  *  Why this file is not `bullet_frames` / `clock_frames` / `render_test`
  *  ---------------------------------------------------------------------
  *  Those three write the frames that *matter*: one picture per milestone with a
  *  caption next to it, so a human (or a diff) can tie an image to a state. That is
  *  the right output for "is the Logo on screen, and is the ball really hitting it",
  *  and the wrong input for an animation: a GIF is the frames **in between**, at a
  *  uniform cadence. Play a milestone set as a GIF and the eye reads a slideshow.
  *
  *  So this recorder drives the same real pages on the same mock panel, at the
  *  firmware cadence (`CGL_CFG_CLOCK_STEP_MS` = 16 ms), and writes **every** frame
  *  of one scene, numbered from `0000`. The frames are plain PPM (the format
  *  `test_image_out.c` already writes), because nothing here should need an image
  *  library; `tools/ppm2gif.py` packs a frame directory into one animated GIF, and
  *  `tools/make_gifs.ps1` runs the whole pipeline for every scene below.
  *
  *      anim_frames <scene> [outdir]        outdir defaults to build/gifs/<scene>
  *
  *  Scenes -- one GIF each:
  *
  *      menu      the highlight bar sliding over the four items, driven by real
  *                CGL_EV_KEY_UP events rather than by poking the selection
  *      trans     the transition gallery: S_IN/S_OUT (the watch), GENIE_IN/OUT
  *                (the smash page) and COVER_UP (the info overlay)
  *      clock     the entrance reveal (the hands sweep up from 12:00, the chapter
  *                ring fills) and then the running second hand with its comet trail
  *      flip      the split-flap clock: all six cards turning on entry, then one
  *                digit a second, the :09 -> :10 rollover and a whole-display flip
  *      smash     one full round of the smash page: the heavy ball inbound, the
  *                impact, the scatter, the settle and the rebuild
  *      bullet    bullet time: inbound, impact, the freeze ramp and the first 90 deg
  *                of the camera's orbit around the stopped debris
  *      overlay   the info page pushed as a translucent overlay: the page below keeps
  *                being drawn (and stays frozen) through it
  *
  *  A scene may run for a few hundred frames and the recorder leaves the PPMs on
  *  disk (that is the point -- they are the GIF's input), so it is **not** registered
  *  with CTest: `ctest` must stay a suite of assertions, not a 50 MB image dump.
  *
  *  Besides the frames it writes `<outdir>/scene.txt`: the frame count, the stride,
  *  the delay a GIF should use and the chapter marks, which is what `ppm2gif.py`
  *  reads when it is not told otherwise. The chapter marks are the honest way to say
  *  "the recording skipped N frames here": `rec()` records uniformly, `gap()` runs
  *  frames without recording them, so a GIF made from this directory is a sequence of
  *  continuous takes with hard cuts between them, never a slow-motion artefact.
  ******************************************************************************
  */
#include <stdio.h>
#include <string.h>

#if defined(_WIN32)
#include <direct.h>
#define ANIM__MKDIR(p) _mkdir(p)
#else
#include <sys/stat.h>
#include <sys/types.h>
#define ANIM__MKDIR(p) mkdir((p), 0777)
#endif

#include <cytgl/cgl_display.h>
#include <cytgl/cgl_screen.h>
#include <cytgl/cgl_page.h>

#include "app_page_smash.h"
#include "app_page_bullet.h"
#include "app_page_menu.h"
#include "app_page_info.h"
#include "app_page_clock.h"
#include "app_page_flipclock.h"
#include "test_image_out.h"

/* --------------------------------------------------------------------------- */
/* Configuration                                                               */
/* --------------------------------------------------------------------------- */

/** The firmware cadence: the same 16 ms the FPS readouts and the tail of
    `examples/common/App/app_page_*.c` assume (CGL_CFG_CLOCK_STEP_MS). */
#define FRAME_MS 16u

/** Longest a single scene may run, in frames (a runaway guard, not a duration). */
#define SCENE_MAX_FRAMES 1200

#define MAX_CHAPTERS 12

/* --------------------------------------------------------------------------- */
/* Mock panel: the same seam as every other snapshot test                      */
/* --------------------------------------------------------------------------- */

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

/* --------------------------------------------------------------------------- */
/* The application, assembled exactly the way the host tests assemble it       */
/* --------------------------------------------------------------------------- */

static cgl_display_t s_display;
static cgl_screen_t s_screen;
static cgl_page_nav_t s_nav;
static app_links_t s_links;
static cgl_page_ctx_t s_ctx;

static app_page_menu_t s_menu;
static app_page_smash_t s_smash;
static app_page_bullet_t s_bullet;
static app_page_info_t s_info;
static app_page_clock_t s_clock;
static app_page_flipclock_t s_flip;

/* --------------------------------------------------------------------------- */
/* Recording state                                                             */
/* --------------------------------------------------------------------------- */

static const char *s_dir = "build/gifs";
static const char *s_scene = "menu";
static const char *s_desc = "";
static char s_fmt[256];
static int s_shot;
static int s_stride = 1;
static uint32_t s_phase; /**< frames run since the last gap(); drives the stride */
static int s_frames;     /**< frames run in total (recorded or not) */

typedef struct
{
    int shot;
    const char *name;
} chapter_t;

static chapter_t s_chapters[MAX_CHAPTERS];
static int s_chapter_count;
static bool s_write_failed;

/* --------------------------------------------------------------------------- */
/* One frame, and the recording around it                                      */
/* --------------------------------------------------------------------------- */

/** Create `path` and every missing parent of it. There is no mkdir -p in C, and a
    recorder that cannot create its own output directory fails in the worst possible
    way: `img_dump_ppm` reports "cannot open" per frame, the scene still prints
    "88 frames", and the run *looks* successful -- which is exactly what happened
    here before this function existed. */
static void mkdir_p(const char *path)
{
    char tmp[600];
    size_t i;

    if ((path == NULL) || (path[0] == '\0'))
    {
        return;
    }
    (void)snprintf(tmp, sizeof(tmp), "%s", path);
    for (i = 1u; tmp[i] != '\0'; i++)
    {
        if ((tmp[i] == '/') || (tmp[i] == '\\'))
        {
            const char sep = tmp[i];

            tmp[i] = '\0';
            (void)ANIM__MKDIR(tmp); /* EEXIST is the common case and is not an error */
            tmp[i] = sep;
        }
    }
    (void)ANIM__MKDIR(tmp);
}

static void rec__dump(void)
{
    char path[600];
    FILE *probe;

    if (s_write_failed)
    {
        return;
    }
    (void)snprintf(path, sizeof(path), s_fmt, s_shot);
    img_dump_ppm(s_fmt, s_shot, s_framebuffer, CGL_CFG_SCREEN_W, CGL_CFG_SCREEN_H);

    /* The image writer has no error channel beyond a printf, and "the frames are
       missing" must not be reported as success. */
    probe = fopen(path, "rb");
    if (probe == NULL)
    {
        (void)printf("  !! anim_frames: cannot write %s -- is the output directory writable?\n", path);
        s_write_failed = true;
        return;
    }
    (void)fclose(probe);
    s_shot++;
}

/** Run one frame at the firmware cadence; record it when the stride says so. */
static void tick(bool record)
{
    cgl_screen_frame(&s_screen, FRAME_MS);
    s_frames++;
    s_phase++;
    if (record && ((s_phase % (uint32_t)s_stride) == 0u))
    {
        rec__dump();
    }
}

/** Record `n` frames (every `stride`-th of them). */
static void rec(int n)
{
    int i;

    for (i = 0; i < n; i++)
    {
        tick(true);
    }
}

/** Run `n` frames **without** recording: dead time between two takes. The stride
    phase restarts, so the next take begins on its own frame 0 -- a cut, not a
    variable-speed stretch. */
static void gap(int n)
{
    int i;

    for (i = 0; i < n; i++)
    {
        tick(false);
    }
    s_phase = 0u;
}

/** Mark a chapter: the frame the next take starts on, and what it shows. */
static void chapter(const char *name)
{
    if (s_chapter_count < MAX_CHAPTERS)
    {
        s_chapters[s_chapter_count].shot = s_shot;
        s_chapters[s_chapter_count].name = name;
        s_chapter_count++;
    }
    (void)printf("\n== %s  (frame %d)\n", name, s_shot);
}

/** Record frames until `done()` says so, or until the frame budget runs out. */
static void rec_until(bool (*done)(void), int max_frames)
{
    int i;

    for (i = 0; (i < max_frames) && !done(); i++)
    {
        tick(true);
    }
}

/* --------------------------------------------------------------------------- */
/* Input, as the port would post it                                            */
/* --------------------------------------------------------------------------- */

static void post(uint8_t kind, uint32_t hold_ms)
{
    cgl_event_t ev;

    (void)memset(&ev, 0, sizeof(ev));
    ev.kind = kind;
    ev.key = 0u;
    ev.hold_ms = hold_ms;
    (void)cgl_screen_post_event(&s_screen, &ev);
}

/** A short press: the menu reads it as "next item". */
static void press_next(void) { post(CGL_EV_KEY_UP, 30u); }
/** A long press: the menu reads it as "enter the selected item" (app_ui posts
    exactly this pair; the pages that do not consume KEY_LONG let it through). */
static void press_enter(void) { post(CGL_EV_KEY_LONG, 900u); }
/** What a long press on a page without its own use for it becomes. */
static void press_back(void) { post(CGL_EV_BACK, 900u); }

/** Install a page as the bottom of the stack (RESET: an instant cut, no transition). */
static void home(cgl_page_t *page)
{
    (void)cgl_page_nav_reset(&s_nav, page);
    tick(false); /* the RESET is committed at this frame boundary */
    s_phase = 0u;
}

static void push(cgl_page_t *page)
{
    (void)cgl_page_nav_push(&s_nav, page);
}

/* --------------------------------------------------------------------------- */
/* Scene 1: the menu                                                           */
/* --------------------------------------------------------------------------- */

static const char *const s_item_name[APP_MENU_ITEMS] = {
    "WATCH FACE", "LOGO SMASH", "BULLET TIME", "SYSTEM INFO",
#if APP_FX_FLIPCLOCK
    "FLIP CLOCK"
#endif
};

static int scene_menu(void)
{
    int i;

    s_desc = "the main menu: the highlight bar slides over the items";

    chapter("the menu, first item selected");
    home(&s_menu.base);
    rec(8);

    /* One press per item, so the GIF loops back onto the frame it started on. The
       count comes from APP_MENU_ITEMS, which is four or five depending on whether
       this build contains the split-flap clock page (see app_page_menu.h).
       `press_next` is the real input path: the page advances the selection in its own
       on_event, and the bar is a tween (MENU_HL_MS = 140 ms), which is the animation.
       The chapter mark goes **before** the take it names, so the manifest says which
       frame each item's slide starts on. */
    for (i = 0; i < APP_MENU_ITEMS; i++)
    {
        press_next();
        chapter(s_item_name[(i + 1) % APP_MENU_ITEMS]);
        rec(20);
    }
    return 0;
}

/* --------------------------------------------------------------------------- */
/* Scene 2: the transition gallery                                             */
/* --------------------------------------------------------------------------- */

static int scene_trans(void)
{
    s_desc = "the transition gallery: S_IN/S_OUT, GENIE_IN/OUT and COVER_UP";

    chapter("the menu, before anything moves");
    home(&s_menu.base);
    rec(8);

    /* --- the watch face takes the S route (declared by the page itself) ----- */
    press_enter(); /* item 0 = the watch face */
    chapter("S_IN: the watch face is poured out of the bottom-right corner");
    rec(40); /* 560 ms at 16 ms = 35 frames, plus the landing */
    gap(8);
    press_back();
    chapter("S_OUT: and sucked back into it along the S");
    rec(40);
    gap(6);

    /* --- the smash page takes the Genie route ------------------------------- */
    press_next(); /* item 1 = the smash page */
    gap(12);      /* let the highlight bar land */
    press_enter();
    chapter("GENIE_IN: the smash page pours out of the Dock");
    rec(40);
    gap(10); /* the ball is inbound; the recording only wants the transition */
    press_back();
    chapter("GENIE_OUT: sucked into the Dock, revealing the menu under it");
    rec(40);
    gap(6);

    /* --- the info page covers the menu ------------------------------------- */
    press_next();
    gap(12);
    press_next();
    gap(12);
    press_enter(); /* item 3 = the info overlay */
    chapter("COVER_UP: the info page covers the menu from below");
    rec(24);
    gap(14);
    press_back();
    chapter("back: the overlay slides away again");
    rec(24);
    return 0;
}

/* --------------------------------------------------------------------------- */
/* Scene 3: the watch face                                                     */
/* --------------------------------------------------------------------------- */

static int scene_clock(void)
{
    s_desc = "the watch face: the entrance reveal, then the running second hand";

    chapter("the entrance: the hands sweep up from 12:00, the chapter ring fills");
    home(&s_clock.base);
    app_page_clock_set_time(&s_clock, 10u, 9u, 36u);
    rec(64); /* CGL_CFG_WATCH_REVEAL_MS = 760 ms = 48 frames, plus the settle */

    chapter("10:09:36: the second hand ticking, with the comet trail behind it");
    rec(120); /* 1.9 s of running time: two snaps of the tick motion */
    return 0;
}

/* --------------------------------------------------------------------------- */
/* Scene 3b: the split-flap clock                                              */
/* --------------------------------------------------------------------------- */

static int scene_flip(void)
{
    s_desc = "the flip clock: six cards turning, then one digit a second";

    /* The page's own entrance: entering it turns all six cards over once, from the
       reading one second earlier -- which is the whole effect in one take. */
    chapter("the entrance: all six cards turn together");
    home(&s_flip.base);
    rec(FLIP_STEPS + 8); /* one turn at 16 ms per step, plus the landing */

    chapter("10:09:00: nothing moves but the colon, once a second");
    app_page_flipclock_set_time(&s_flip, 10u, 9u, 0u);
    rec(20);

    chapter("the second turns: one card flips, the rest stand still");
    rec(70); /* the boundary plus the 30 steps of the turn */

    chapter(":09 -> :10: the tens of seconds turns with the units");
    app_page_flipclock_set_time(&s_flip, 10u, 9u, 9u);
    rec(140); /* two boundaries */

    chapter("a short press: the whole display turns over at once");
    app_page_flipclock_flip_all(&s_flip);
    rec(FLIP_STEPS + 8);
    return 0;
}

/* --------------------------------------------------------------------------- */
/* Scene 4: the smash page                                                     */
/* --------------------------------------------------------------------------- */

/** One full round is over when the debris scene has restarted **by itself**: the
    page's own on_enter calls restart once, so counting from zero would end the take
    on its first frame (the counter is a total, not "rounds since entry"). */
static uint32_t s_smash_base;

/** The dot count while the matrix is still intact, for the impact test below. */
static uint16_t s_smash_dots;

static bool smash__rebuilt(void)
{
    return app_page_smash_smashes(&s_smash) > s_smash_base;
}

/** The impact: the first dots knocked out of the matrix. There is no public
    "the heavy ball touched the Logo" flag -- the page steps physics and the debris
    module judges -- and the frame number is not a fact either (the moment the ball
    reaches the matrix depends on its speed and start position). What is a fact is
    the dot count, so that is what this asks: ten dots gone means the ball is in.
    (The bounce ball also knocks dots away, but one or two at a time, and it has not
    reached the matrix this early.) */
static bool smash__impacted(void)
{
    return (uint32_t)app_page_smash_active_dots(&s_smash) + 10u <= (uint32_t)s_smash_dots;
}

static int scene_smash(void)
{
    s_desc = "the smash page: inbound ball, impact, scatter, settle, self-rebuild";

    chapter("the heavy ball is inbound, the dot matrix is intact");
    home(&s_smash.base); /* on_enter restarts the round */
    s_smash_base = app_page_smash_smashes(&s_smash);
    rec(12);
    s_smash_dots = app_page_smash_active_dots(&s_smash);
    rec_until(smash__impacted, SCENE_MAX_FRAMES);

    /* Everything from the impact to the rebuild is one continuous take: the
       interesting part is the middle, and choosing frames inside it by hand is how
       a recording turns into a slideshow. */
    chapter("impact: the ball ploughs through the dot matrix");
    rec_until(smash__rebuilt, SCENE_MAX_FRAMES);
    rec(30);

    (void)printf("\n  round: %u smash(es), %u dots alive, %d frames run\n",
                 (unsigned)app_page_smash_smashes(&s_smash),
                 (unsigned)app_page_smash_active_dots(&s_smash), s_frames);
    return 0;
}

/* --------------------------------------------------------------------------- */
/* Scene 5: bullet time                                                        */
/* --------------------------------------------------------------------------- */

static bool bullet__flying(void)
{
    return app_page_bullet_phase(&s_bullet) >= (uint8_t)BULLET_PHASE_FLY;
}

static bool bullet__frozen(void)
{
    return app_page_bullet_phase(&s_bullet) >= (uint8_t)BULLET_PHASE_FREEZE;
}

static bool bullet__orbiting(void)
{
    return app_page_bullet_phase(&s_bullet) >= (uint8_t)BULLET_PHASE_ORBIT;
}

static bool bullet__quarter_turn(void)
{
    return app_page_bullet_yaw_deg(&s_bullet) >= 90u;
}

static int scene_bullet(void)
{
    s_desc = "bullet time: inbound, impact, the freeze ramp and the orbit";

    /* Each chapter starts on the frame the page's own state machine says the phase
       began -- not on a frame number picked here, which would silently stop being
       true the moment `BULLET_*_MS` is retuned. */
    chapter("the ball is inbound (BUILD)");
    home(&s_bullet.base);
    rec_until(bullet__flying, SCENE_MAX_FRAMES);

    chapter("impact (FLY): the debris is thrown at full speed");
    rec_until(bullet__frozen, SCENE_MAX_FRAMES);

    chapter("the freeze ramp: time scale 256 -> 0");
    rec_until(bullet__orbiting, SCENE_MAX_FRAMES);

    chapter("the orbit: the camera turns around debris that is not moving");
    rec_until(bullet__quarter_turn, SCENE_MAX_FRAMES);

    (void)printf("\n  round: %u alive, time scale %u, yaw %u deg, %d frames run\n",
                 (unsigned)app_page_bullet_alive(&s_bullet),
                 (unsigned)app_page_bullet_time_scale(&s_bullet),
                 (unsigned)app_page_bullet_yaw_deg(&s_bullet), s_frames);
    return 0;
}

/* --------------------------------------------------------------------------- */
/* Scene 6: the translucent overlay                                            */
/* --------------------------------------------------------------------------- */

/** Read while the overlay is up, printed after it leaves (see scene_overlay). */
static bool s_overlay_paused;
static uint16_t s_overlay_dots;

static int scene_overlay(void)
{
    s_desc = "the info page as a translucent overlay (alpha 190) over the smash page";

    chapter("the smash page runs");
    home(&s_smash.base);
    rec(40);

    /* The application reaches this page through the menu (a long press on item 3);
       the recorder pushes it directly, because the point of this scene is the
       compositing, not the route. */
    chapter("COVER_UP: the info page comes up at alpha 190");
    push(&s_info.base);
    rec(26);

    chapter("the dot matrix below keeps being drawn -- and stays frozen -- through it");
    rec(60);
    /* Read it **while the overlay is still up**: after the pop the page below is
       resumed, and "is it paused" would answer "no" for the wrong reason. */
    s_overlay_paused = app_page_smash_is_paused(&s_smash);
    s_overlay_dots = app_page_smash_active_dots(&s_smash);

    chapter("back: the overlay leaves and the page below is uncovered");
    press_back();
    rec(24);

    (void)printf("\n  while covered: smash page paused = %s, %u dots alive\n",
                 s_overlay_paused ? "yes" : "no", (unsigned)s_overlay_dots);
    return 0;
}

/* --------------------------------------------------------------------------- */
/* Scene table                                                                 */
/* --------------------------------------------------------------------------- */

typedef struct
{
    const char *name;
    int (*run)(void);
    int stride; /**< 1 = every frame; 2 halves the GIF and reads as 30 fps */
} scene_t;

static const scene_t s_scenes[] = {
    { "menu", scene_menu, 1 },
    { "trans", scene_trans, 2 },
    { "clock", scene_clock, 1 },
    { "flip", scene_flip, 1 },
    { "smash", scene_smash, 1 },
    { "bullet", scene_bullet, 2 },
    { "overlay", scene_overlay, 2 },
};

#define SCENE_COUNT ((int)(sizeof(s_scenes) / sizeof(s_scenes[0])))

/* --------------------------------------------------------------------------- */
/* main                                                                        */
/* --------------------------------------------------------------------------- */

static void usage(const char *argv0)
{
    int i;

    (void)printf("usage: %s <scene> [outdir]\n\nscenes:\n", argv0);
    for (i = 0; i < SCENE_COUNT; i++)
    {
        (void)printf("  %-8s %s\n", s_scenes[i].name, (s_scenes[i].stride == 1)
                                                       ? "every frame (20 ms per GIF frame)"
                                                       : "every 2nd frame (30 ms per GIF frame)");
    }
    (void)printf("  all      every scene above, into <outdir>/<scene>/\n");
}

/** Write the little manifest the GIF tool reads: what this directory contains. */
static void write_meta(void)
{
    char path[256];
    FILE *f;
    int i;
    const int delay_cs = ((s_stride * (int)FRAME_MS) + 5) / 10;

    (void)snprintf(path, sizeof(path), "%s/scene.txt", s_dir);
    f = fopen(path, "wb");
    if (f == NULL)
    {
        (void)printf("  !! cannot write %s\n", path);
        return;
    }
    (void)fprintf(f, "# written by tests/anim_frames.c -- read by tools/ppm2gif.py\n");
    (void)fprintf(f, "scene=%s\n", s_scene);
    (void)fprintf(f, "desc=%s\n", s_desc);
    (void)fprintf(f, "width=%d\n", CGL_CFG_SCREEN_W);
    (void)fprintf(f, "height=%d\n", CGL_CFG_SCREEN_H);
    (void)fprintf(f, "frames=%d\n", s_shot);
    (void)fprintf(f, "stride=%d\n", s_stride);
    (void)fprintf(f, "frame_ms=%u\n", (unsigned)FRAME_MS);
    (void)fprintf(f, "delay_cs=%d\n", delay_cs);
    (void)fprintf(f, "frames_run=%d\n", s_frames);
    for (i = 0; i < s_chapter_count; i++)
    {
        (void)fprintf(f, "chapter=%d %s\n", s_chapters[i].shot, s_chapters[i].name);
    }
    (void)fclose(f);
    (void)printf("  %s\n", path);
}

static int run_scene(const scene_t *sc)
{
    s_scene = sc->name;
    s_stride = sc->stride;
    s_shot = 0;
    s_frames = 0;
    s_phase = 0u;
    s_chapter_count = 0;
    s_desc = "";
    s_write_failed = false;

    mkdir_p(s_dir);
    (void)snprintf(s_fmt, sizeof(s_fmt), "%s/%%04d.ppm", s_dir);

    (void)printf("\n=== scene \"%s\" -> %s/ (stride %d, %u ms per frame)\n",
                 s_scene, s_dir, s_stride, (unsigned)(FRAME_MS * (uint32_t)s_stride));

    if (sc->run() != 0)
    {
        return 1;
    }
    if (s_write_failed)
    {
        (void)printf("=== scene \"%s\": FAILED after %d frames (see above)\n", s_scene, s_shot);
        return 1;
    }
    write_meta();
    (void)printf("=== scene \"%s\": %d frames (%d run) -> %s/\n",
                 s_scene, s_shot, s_frames, s_dir);
    return 0;
}

int main(int argc, char **argv)
{
    static char dir[512];
    const scene_t *only = NULL;
    int i;

    if (argc < 2)
    {
        usage(argv[0]);
        return 2;
    }

    /* Set up the application once; every scene resets the navigation stack, and the
       pages are static, so a scene can follow another in the same process. In
       practice the driver script runs one process per scene (a GIF per directory). */
    if (cgl_display_init(&s_display, &s_mock_drv, NULL) != 0)
    {
        return 1;
    }
    cgl_page_nav_init(&s_nav, "gifs",
                      cgl_rect(0, 0, (int16_t)(CGL_CFG_SCREEN_W - 1),
                               (int16_t)(CGL_CFG_SCREEN_H - 1)));

    s_links.smash = &s_smash;
    s_links.bullet = &s_bullet;
    s_links.menu = &s_menu;
    s_links.info = &s_info;
    s_links.clock = &s_clock;
    s_links.flip = &s_flip;

    s_ctx.screen = &s_screen;
    s_ctx.nav = &s_nav;
    s_ctx.app = &s_links;

    app_page_menu_attach(&s_menu.base, &s_ctx);
    app_page_smash_attach(&s_smash.base, &s_ctx);
    app_page_bullet_attach(&s_bullet.base, &s_ctx);
    app_page_info_attach(&s_info.base, &s_ctx);
    app_page_clock_attach(&s_clock.base, &s_ctx);
    app_page_flipclock_attach(&s_flip.base, &s_ctx);
    app_page_clock_attach(&s_clock.base, &s_ctx);

    if (cgl_screen_init(&s_screen, &s_display, &s_nav) != 0)
    {
        return 1;
    }

    if (strcmp(argv[1], "all") == 0)
    {
        const char *root = (argc > 2) ? argv[2] : "build/gifs";

        for (i = 0; i < SCENE_COUNT; i++)
        {
            (void)snprintf(dir, sizeof(dir), "%s/%s", root, s_scenes[i].name);
            s_dir = dir;
            if (run_scene(&s_scenes[i]) != 0)
            {
                return 1;
            }
        }
        return 0;
    }

    for (i = 0; i < SCENE_COUNT; i++)
    {
        if (strcmp(argv[1], s_scenes[i].name) == 0)
        {
            only = &s_scenes[i];
            break;
        }
    }
    if (only == NULL)
    {
        (void)printf("anim_frames: unknown scene \"%s\"\n\n", argv[1]);
        usage(argv[0]);
        return 2;
    }

    if (argc > 2)
    {
        s_dir = argv[2];
    }
    else
    {
        (void)snprintf(dir, sizeof(dir), "build/gifs/%s", only->name);
        s_dir = dir;
    }

    return run_scene(only);
}
