// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    app_page_fx.c
  * @brief   Particles + gestures. See app_page_fx.h for what it demonstrates and
  *          why the finger is scripted.
  ******************************************************************************
  */
#include "app_page_fx.h"

#include <cytgl/cytgl_config.h>
#include <cytgl/cgl_blur.h>

#if APP_FX_SHOWCASE

/* -------------------------------------------------------------------------- */
/* Layout                                                                     */
/* -------------------------------------------------------------------------- */

#define PAGE_FONT (&cgl_font_8x16)
#define PAGE_BAR_H 18

#define COL_BAR CGL_RGB565(24, 28, 40)
#define COL_SEP CGL_RGB565(96, 106, 132)
#define COL_DIM CGL_RGB565(150, 158, 176)

#define FX_X 4
#define FX_Y 22
#define FX_W (CGL_CFG_SCREEN_W - 8)
#define FX_H (CGL_CFG_SCREEN_H - FX_Y - 2)

/** The flame's base: a wide, short rectangle at the bottom of the viewport. */
#define FX_FIRE_Y 150

/* -------------------------------------------------------------------------- */
/* The recorded finger                                                        */
/*                                                                            */
/* One entry = "sit here for N logical steps, posting this event once". The three */
/* motions are chosen to land on three different recogniser answers, and the      */
/* numbers are what does it:                                                   */
/*                                                                            */
/*   pressing and releasing with the finger *inside the slop*                  */
/*                                    -> TAP                                   */
/*   moving 36 px over 9 steps (4 px/step)                                     */
/*                                    -> DRAG (too slow to be a swipe)          */
/*   moving 100 px over 4 steps (25 px/step)                                   */
/*                                    -> SWIPE_RIGHT (past the min speed)       */
/*                                                                            */
/* The script loops, so all three answers are visible within about four seconds   */
/* without touching anything -- which is what a demo on a board with one key      */
/* needs.                                                                        */
/* -------------------------------------------------------------------------- */

static const app_fx_finger_step_t FX_FINGER[] = {
    { 60, 120, (uint8_t)CGL_EV_TOUCH_DOWN, 3u },
    { 60, 120, (uint8_t)CGL_EV_TOUCH_MOVE, 2u }, /* a jitter inside the slop: still a tap */
    { 60, 120, (uint8_t)CGL_EV_TOUCH_UP,   8u },

    { 40, 130, (uint8_t)CGL_EV_TOUCH_DOWN, 3u },
    { 52, 130, (uint8_t)CGL_EV_TOUCH_MOVE, 3u },
    { 64, 130, (uint8_t)CGL_EV_TOUCH_MOVE, 3u },
    { 76, 130, (uint8_t)CGL_EV_TOUCH_MOVE, 3u },
    { 76, 130, (uint8_t)CGL_EV_TOUCH_UP,   8u },

    { 40, 150, (uint8_t)CGL_EV_TOUCH_DOWN, 3u },
    { 140, 150, (uint8_t)CGL_EV_TOUCH_MOVE, 4u },
    { 140, 150, (uint8_t)CGL_EV_TOUCH_UP,  24u },
};

#define FX_FINGER_STEPS ((uint8_t)(sizeof(FX_FINGER) / sizeof(FX_FINGER[0])))

static const char *fx__gesture_name(uint8_t g)
{
    switch (g)
    {
    case (uint8_t)CGL_GEST_TAP:          return "TAP";
    case (uint8_t)CGL_GEST_LONG_PRESS:   return "LONG";
    case (uint8_t)CGL_GEST_DRAG_BEGIN:   return "DRAG";
    case (uint8_t)CGL_GEST_DRAG_MOVE:    return "DRAG";
    case (uint8_t)CGL_GEST_DRAG_END:     return "DRAG END";
    case (uint8_t)CGL_GEST_SWIPE_LEFT:   return "SWIPE <-";
    case (uint8_t)CGL_GEST_SWIPE_RIGHT:  return "SWIPE ->";
    case (uint8_t)CGL_GEST_SWIPE_UP:     return "SWIPE ^";
    case (uint8_t)CGL_GEST_SWIPE_DOWN:   return "SWIPE v";
    default:                             return "IDLE";
    }
}

/* -------------------------------------------------------------------------- */
/* The two overlay/backdrop widgets                                           */
/* -------------------------------------------------------------------------- */

/** Paint one band of an emitter's pool. Does not clear: see app_fx_layer_t. */
static void fx__layer_draw(cgl_widget_t *w, cgl_canvas_t *c)
{
    const app_fx_layer_t *p = (const app_fx_layer_t *)w;

    if (p->em == NULL)
    {
        return;
    }
    (void)cgl_emitter_view_draw_band(p->em, c, c->origin_y,
                                    (int16_t)(c->origin_y + c->height));
}

static const cgl_widget_vt_t fx__layer_vt = {
    .type = "fx_layer",
    .draw = fx__layer_draw,
    .update = NULL,
    .event = NULL,
};

/**
 * The backdrop: the sky, the heat at the flame's base, then the scripted finger on
 * top of it. It reads the page's finger position through the page pointer -- the page
 * is static, the widget is a member of it, and the draw callback has no other way to
 * know where a simulated finger is.
 *
 * The sky used to be a **radial** ramp centred on the flame's base, and that is the
 * one line in this file worth explaining, because it is the difference between a
 * page that runs and a page that does not. In a band renderer this widget is drawn
 * once per *damaged band* -- 38 times a frame here -- and a radial ramp pays an
 * integer square root, a division and a ramp walk **per pixel**, so a disc covering
 * the viewport walks ~42 000 of them per pass, ~1.6 million per frame. Measured
 * (`tests/perf_host_test.c`): 1.5-2.0 ms on a host core, i.e. most of a 16 ms frame
 * *before* anything else is drawn -- and 180 ms per frame under the suction warp the
 * navigator's POP transition installs, which is precisely the "the exit animation is
 * choppy too" this page was reported with. The vertical ramp below costs one ramp
 * sample per row (0.15 ms a whole screen, 50x a flat fill instead of 600x), and the
 * radial primitive is still on show where it is affordable: the gallery's card, mode
 * 3, at 169 x 50 (see app_page_gallery.c).
 */
static void fx__backdrop_draw(cgl_widget_t *w, cgl_canvas_t *c)
{
    app_page_fx_t *p = (app_page_fx_t *)w->user;

    if (p == NULL)
    {
        return;
    }
    cgl_canvas_fill_rect(c, w->frame, CGL_RGB565(10, 10, 18));
    /* The sky: dark at the top, warm where the flame sits. `p->sky` is a vertical
       ramp, so this is a per-row fill and not a per-pixel walk. */
    cgl_canvas_fill_rect_gradient_stops(c, w->frame, &p->sky);

    /* The heat: a soft disc at the flame's base. The blur module's coverage ramp is a
       squared-distance compare per pixel with **no** square root, so a glow costs its
       own area per band and nothing more. */
    cgl_canvas_disc_soft(c, 160, FX_FIRE_Y, 26, 20u, CGL_RGB565(190, 90, 25), 150u);

    /* The finger: a soft disc, so "the recogniser is being fed this point" is
       visible rather than a claim in a comment. */
    cgl_canvas_disc_soft(c, p->finger_x, p->finger_y, 7, 6u, CGL_COLOR_CREAM, 190u);
}

static const cgl_widget_vt_t fx__backdrop_vt = {
    .type = "fx_backdrop",
    .draw = fx__backdrop_draw,
    .update = NULL,
    .event = NULL,
};

/* -------------------------------------------------------------------------- */
/* Presets                                                                    */
/* -------------------------------------------------------------------------- */

/**
 * The flame. A wide, short rectangle at the bottom emitting slowly upwards, losing
 * speed to drag and jittered by turbulence so it curls; the ramp runs white-hot ->
 * amber -> dark red -> transparent, and the last stop's **alpha 0** is what makes
 * the top of the flame fade out instead of stopping.
 *
 * It is built from `cgl_emitter_desc_default()` and then edited, rather than
 * zero-initialised: an all-zero descriptor is rejected by `cgl_emitter_set_desc()`
 * (`life_max == 0`, `vmax == 0`), so starting from the reference makes "what did I
 * forget" a diff instead of a guess.
 */
static void fx__make_fire(cgl_emitter_t *e)
{
    cgl_emitter_desc_t d;

    cgl_emitter_desc_default(&d);
    d.shape = (uint8_t)CGL_EMITTER_SHAPE_RECT;
    d.shape_w_q4 = (int16_t)CGL_EMITTER_PX(26);
    d.shape_h_q4 = (int16_t)CGL_EMITTER_PX(2);
    d.dir_a = (uint8_t)CGL_EMITTER_UP;
    d.cone_a = 22u;
    d.vmin_q4 = (int16_t)CGL_EMITTER_PX(1);
    d.vmax_q4 = (int16_t)CGL_EMITTER_PX(3);
    d.life_min = 18u;
    d.life_max = 46u;
    d.rate_q8 = 150u; /* 0.59 particles per logical step */
    d.ax_q4 = 0;
    d.ay_q4 = (int16_t)(-CGL_EMITTER_PX(1) / 4); /* a slow upward acceleration */
    d.turb_q4 = (int16_t)CGL_EMITTER_PX(1);
    d.drag_shift = 5u;
    d.size = 3u;
    d.draw = (uint8_t)CGL_EMITTER_DRAW_DOT;

    /* * The descriptor first, the ramp second -- the order is not cosmetic. The ramp
     * is stored **inside** the emitter's descriptor (`stop_count` and `stop[]`), and
     * `cgl_emitter_set_desc()` replaces that whole struct, so a ramp built before the
     * install is silently overwritten by it: `stop_count` reads back as 0, every particle
     * samples to alpha 0, and a pool full of live particles paints **nothing**. That was
     * this page's state for its whole first version -- its own test asserted "particles
     * are alive", which stayed true (the count is right, the canvas is empty), which is
     * why that test now also asserts a painted pixel. */
    (void)cgl_emitter_set_desc(e, &d);

    cgl_emitter_clear_ramp(e);
    (void)cgl_emitter_add_stop(e, 0u, CGL_COLOR_WHITE, 256u);
    (void)cgl_emitter_add_stop(e, 80u, CGL_COLOR_AMBER, 230u);
    (void)cgl_emitter_add_stop(e, 170u, CGL_RGB565(150, 40, 10), 150u);
    (void)cgl_emitter_add_stop(e, 255u, CGL_RGB565(60, 10, 10), 0u);
}

/** The fountain: a disc source emitting **downwards** in every direction, fast,
    short-lived, drawn as glows. `cone_a = 128` is a half plane, so it sprays; the
    origin sweeps across the panel (see fx__step), which is what makes "the nozzle
    can be moved without reloading the descriptor" visible. */
static void fx__make_spark(cgl_emitter_t *e)
{
    cgl_emitter_desc_t d;

    cgl_emitter_desc_default(&d);
    d.shape = (uint8_t)CGL_EMITTER_SHAPE_DISC;
    d.shape_w_q4 = (int16_t)CGL_EMITTER_PX(3);
    d.dir_a = (uint8_t)CGL_EMITTER_DOWN;
    d.cone_a = 40u;
    d.vmin_q4 = (int16_t)CGL_EMITTER_PX(4);
    d.vmax_q4 = (int16_t)CGL_EMITTER_PX(7);
    d.life_min = 10u;
    d.life_max = 26u;
    d.rate_q8 = 90u;
    d.ax_q4 = 0;
    d.ay_q4 = (int16_t)(CGL_EMITTER_PX(1) / 3);
    d.turb_q4 = 0;
    d.drag_shift = 0u;
    d.size = 3u;
    d.draw = (uint8_t)CGL_EMITTER_DRAW_GLOW;

    /* Descriptor first, ramp second: see the note in fx__make_fire(). */
    (void)cgl_emitter_set_desc(e, &d);

    cgl_emitter_clear_ramp(e);
    (void)cgl_emitter_add_stop(e, 0u, CGL_COLOR_WHITE, 256u);
    (void)cgl_emitter_add_stop(e, 110u, CGL_RGB565(90, 200, 255), 200u);
    (void)cgl_emitter_add_stop(e, 255u, CGL_RGB565(20, 40, 120), 0u);
}

/** The burst: `rate_q8 = 0` -- it never emits on its own. Its only source of
    particles is `cgl_emitter_emit()`, which the tap callback calls. Slow, wide,
    short-lived and bright: the "press ripple". */
static void fx__make_burst(cgl_emitter_t *e)
{
    cgl_emitter_desc_t d;

    cgl_emitter_desc_default(&d);
    d.shape = (uint8_t)CGL_EMITTER_SHAPE_DISC;
    d.shape_w_q4 = (int16_t)CGL_EMITTER_PX(5);
    d.dir_a = 0u;
    d.cone_a = 128u; /* every direction */
    d.vmin_q4 = (int16_t)CGL_EMITTER_PX(1);
    d.vmax_q4 = (int16_t)(CGL_EMITTER_PX(1) + (CGL_EMITTER_PX(1) / 2));
    d.life_min = 12u;
    d.life_max = 30u;
    d.rate_q8 = 0u;
    d.ax_q4 = 0;
    d.ay_q4 = 0;
    d.turb_q4 = 0;
    d.drag_shift = 3u;
    d.size = 2u;
    d.draw = (uint8_t)CGL_EMITTER_DRAW_DOT;

    /* Descriptor first, ramp second: see the note in fx__make_fire(). */
    (void)cgl_emitter_set_desc(e, &d);

    cgl_emitter_clear_ramp(e);
    (void)cgl_emitter_add_stop(e, 0u, CGL_COLOR_CREAM, 256u);
    (void)cgl_emitter_add_stop(e, 150u, CGL_COLOR_AMBER, 160u);
    (void)cgl_emitter_add_stop(e, 255u, CGL_RGB565(80, 40, 10), 0u);
}

/* -------------------------------------------------------------------------- */
/* Gesture callback                                                           */
/* -------------------------------------------------------------------------- */

/**
 * One recognised gesture. This is the whole point of the page: the recogniser
 * reports a **press point**, and the burst is emitted there -- so "the tap landed
 * where you touched" is visible in one frame rather than argued about.
 *
 * A SWIPE only moves the status line: it is there to prove the recogniser
 * distinguishes "a long slow drag" from "a short fast one", which is the property
 * the module's own test asserts numerically.
 */
static void fx__gesture(const cgl_gesture_ev_t *g, void *user)
{
    app_page_fx_t *p = (app_page_fx_t *)user;

    p->gesture = g->kind;
    if ((g->kind == (uint8_t)CGL_GEST_TAP) && (p->burst != NULL))
    {
        cgl_emitter_set_origin(p->burst, (int32_t)g->x0 * CGL_EMITTER_ONE,
                               (int32_t)g->y0 * CGL_EMITTER_ONE);
        (void)cgl_emitter_emit(p->burst, 22u);
        p->taps++;
    }
    cgl_widget_invalidate(&p->backdrop);
}

/* -------------------------------------------------------------------------- */
/* Page                                                                       */
/* -------------------------------------------------------------------------- */

static void fx__status(app_page_fx_t *p)
{
    /* "TAP n  <GESTURE>": hand-built, there is no printf in this project. */
    char t[28];
    uint8_t i = 0u;
    const char *name = fx__gesture_name(p->gesture);
    uint32_t n = p->taps % 1000u;

    t[i++] = 'B';
    t[i++] = 'U';
    t[i++] = 'R';
    t[i++] = 'S';
    t[i++] = 'T';
    t[i++] = ' ';
    t[i++] = (char)('0' + (char)(n / 100u));
    t[i++] = (char)('0' + (char)((n / 10u) % 10u));
    t[i++] = (char)('0' + (char)(n % 10u));
    t[i++] = ' ';
    t[i++] = ' ';
    while ((*name != '\0') && (i < 26u))
    {
        t[i++] = *name++;
    }
    t[i] = '\0';
    cgl_label_set_text(&p->status, t);
}

static void fx__create(cgl_page_t *page)
{
    app_page_fx_t *p = (app_page_fx_t *)page;
    cgl_rect_t screen = cgl_rect(0, 0, (int16_t)(CGL_CFG_SCREEN_W - 1), (int16_t)(CGL_CFG_SCREEN_H - 1));
    cgl_rect_t view = cgl_rect_wh(FX_X, FX_Y, FX_W, FX_H);

    cgl_panel_init(&p->root, "fx.root", screen, CGL_CFG_BG_COLOR, CGL_CFG_BG_COLOR);
    p->root.base.flags |= CGL_WF_CLIP;
    cgl_page_set_root(page, &p->root.base);

    cgl_panel_init(&p->top_bar, "fx.top_bar",
                  cgl_rect_wh(0, 0, CGL_CFG_SCREEN_W, PAGE_BAR_H), COL_BAR, COL_BAR);
    cgl_panel_init(&p->top_sep, "fx.top_sep",
                  cgl_rect_wh(0, PAGE_BAR_H, CGL_CFG_SCREEN_W, 1), COL_SEP, COL_SEP);
    cgl_label_init(&p->title, "fx.title", cgl_rect_wh(6, 0, 110, PAGE_BAR_H),
                  PAGE_FONT, "Particles", CGL_CFG_FG_COLOR, COL_BAR, false);
    cgl_label_init(&p->status, "fx.status", cgl_rect_wh(110, 0, 204, PAGE_BAR_H),
                  PAGE_FONT, "BURST 000  IDLE", COL_DIM, COL_BAR, false);
    cgl_label_set_align(&p->status, CGL_ALIGN_RIGHT);

    /* --- the backdrop ---------------------------------------------------------
       A **vertical** ramp: dark at the top, warm where the flame sits. It is the
       cheap half of the gradient module, and the choice is a cost decision rather
       than an aesthetic one -- this widget is redrawn once per damaged band, i.e. 38
       times a frame, so a per-pixel painter here is charged 38 times per frame. See
       `fx__backdrop_draw()` for the measurements and for where the radial painter
       still lives. */
    p->sky.dir = (uint8_t)CGL_GRAD_V;
    (void)cgl_gradient_add_stop(&p->sky, 0u, CGL_RGB565(16, 20, 40));
    (void)cgl_gradient_add_stop(&p->sky, 160u, CGL_RGB565(60, 30, 10));
    (void)cgl_gradient_add_stop(&p->sky, 256u, CGL_RGB565(120, 60, 10));
    cgl_widget_init(&p->backdrop, &fx__backdrop_vt, "fx.backdrop", view);
    p->backdrop.user = (void *)p;

    /* --- the three emitters --------------------------------------------------- */
    p->fire = cgl_emitter_init(&p->fire_store, (uint32_t)sizeof(p->fire_store));
    p->spark = cgl_emitter_init(&p->spark_store, (uint32_t)sizeof(p->spark_store));
    p->burst = cgl_emitter_init(&p->burst_store, (uint32_t)sizeof(p->burst_store));

    if ((p->fire != NULL) && (p->spark != NULL) && (p->burst != NULL))
    {
        fx__make_fire(p->fire);
        fx__make_spark(p->spark);
        fx__make_burst(p->burst);

        cgl_emitter_set_origin(p->fire, (int32_t)160 * CGL_EMITTER_ONE,
                               (int32_t)FX_FIRE_Y * CGL_EMITTER_ONE);
        cgl_emitter_set_origin(p->spark, (int32_t)60 * CGL_EMITTER_ONE,
                               (int32_t)(FX_Y + 10) * CGL_EMITTER_ONE);
        cgl_emitter_set_tag(p->fire, 1u);
        cgl_emitter_set_tag(p->spark, 2u);
        cgl_emitter_set_tag(p->burst, 3u);
    }

    p->fire_layer.em = p->fire;
    p->spark_layer.em = p->spark;
    p->burst_layer.em = p->burst;
    cgl_widget_init(&p->fire_layer.base, &fx__layer_vt, "fx.fire", view);
    cgl_widget_init(&p->spark_layer.base, &fx__layer_vt, "fx.spark", view);
    cgl_widget_init(&p->burst_layer.base, &fx__layer_vt, "fx.burst", view);

    /* --- the recogniser ------------------------------------------------------- */
    cgl_touch_init(&p->touch, fx__gesture, p);

    p->finger_idx = 0u;
    p->finger_left = 0u;
    p->ms = 0u;
    p->finger_x = FX_FINGER[0].x;
    p->finger_y = FX_FINGER[0].y;
    p->gesture = (uint8_t)CGL_GEST_NONE;
    p->taps = 0u;

    cgl_widget_add_child(&p->root.base, &p->top_bar.base);
    cgl_widget_add_child(&p->root.base, &p->top_sep.base);
    cgl_widget_add_child(&p->root.base, &p->title.base);
    cgl_widget_add_child(&p->root.base, &p->status.base);
    cgl_widget_add_child(&p->root.base, &p->backdrop);
    cgl_widget_add_child(&p->root.base, &p->fire_layer.base);
    cgl_widget_add_child(&p->root.base, &p->spark_layer.base);
    cgl_widget_add_child(&p->root.base, &p->burst_layer.base);

    fx__status(p);
}

/** Play the next entry of the recorded finger, if the current one has expired. */
static void fx__finger(app_page_fx_t *p)
{
    const app_fx_finger_step_t *s;
    cgl_event_t ev;

    if (p->finger_left > 0u)
    {
        p->finger_left--;
        return;
    }
    s = &FX_FINGER[p->finger_idx];
    p->finger_left = (uint8_t)(s->steps - 1u);
    p->finger_idx = (uint8_t)((p->finger_idx + 1u) % FX_FINGER_STEPS);
    p->finger_x = s->x;
    p->finger_y = s->y;

    ev.kind = s->kind;
    ev.key = 0u;
    ev.x = s->x;
    ev.y = s->y;
    ev.hold_ms = 0u;
    (void)cgl_touch_feed(&p->touch, &ev, p->ms);
    cgl_widget_invalidate(&p->backdrop);
}

static void fx__step(cgl_page_t *page, uint32_t step_ms)
{
    app_page_fx_t *p = (app_page_fx_t *)page;
    uint32_t before;

    before = p->ms;
    p->ms += step_ms;

    /* (1) the scripted finger -> the recogniser */
    fx__finger(p);

    /* (2) the emitters advance one logical step each. The rate limit inside
           `cgl_emitter_step()` is what turns `rate_q8` into "how many particles
           this step", so a pool that is exactly full runs at exactly the rate
           rather than dropping every other spawn. */
    if (p->fire != NULL)
    {
        cgl_emitter_step(p->fire);
    }
    if (p->burst != NULL)
    {
        cgl_emitter_step(p->burst);
    }
    if (p->spark != NULL)
    {
        /* The sweeping nozzle: `set_origin` writes two fields and touches nothing
           else, which is the whole reason the descriptor is separated from the
           per-frame quantities. */
        int16_t x = (int16_t)(160 + ((int16_t)((p->ms / 12u) % 200u) - 100));

        cgl_emitter_set_origin(p->spark, (int32_t)x * CGL_EMITTER_ONE,
                               (int32_t)(FX_Y + 8) * CGL_EMITTER_ONE);
        cgl_emitter_step(p->spark);
    }

    /* (3) damage. Particles move every step, and the finger moves with the script,
           so the whole viewport is repainted -- which is exactly the band
           renderer's cost model: one band is redrawn from the tree, so marking the
           three layers is enough for everything in those bands to be re-drawn. */
    cgl_widget_invalidate(&p->fire_layer.base);
    cgl_widget_invalidate(&p->spark_layer.base);
    cgl_widget_invalidate(&p->burst_layer.base);

    /* (4) the status line is refreshed at 8 Hz, not 60: it is text on one line of
           the top band, and rewriting it every step would damage that band forever
           for a readout nobody can read at 60 Hz. The boundary is detected by the
           millisecond counter **crossing** a multiple of 125, which is exact even
           when `step_ms` does not divide it. */
    if ((before / 125u) != (p->ms / 125u))
    {
        fx__status(p);
    }
}

static const cgl_page_vt_t fx__vt = {
    .type = "page_fx",
    .on_create = fx__create,
    .on_destroy = NULL,
    .on_enter = NULL,
    .on_exit = NULL,
    .on_pause = NULL,
    .on_resume = NULL,
    .on_step = fx__step,
    .on_frame = NULL,
    .on_event = NULL, /* no key of its own: this page shows, it does not ask */
};

void app_page_fx_attach(cgl_page_t *page, const cgl_page_ctx_t *ctx)
{
    app_page_fx_t *p = (app_page_fx_t *)page;

    cgl_page_init(page, &fx__vt, "fx", (void *)ctx);
    p->screen = (ctx != NULL) ? ctx->screen : NULL;
    p->links = ((ctx != NULL) ? (app_links_t *)ctx->app : NULL);
}

#else /* !APP_FX_SHOWCASE */

void app_page_fx_attach(cgl_page_t *page, const cgl_page_ctx_t *ctx)
{
    (void)page;
    (void)ctx;
}

#endif /* APP_FX_SHOWCASE */
