// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    app_page_rigid.c
  * @brief   Rigid bodies. See app_page_rigid.h for the four things it shows.
  ******************************************************************************
  */
#include "app_page_rigid.h"

#include <cytgl/cytgl_config.h>

#if APP_FX_SHOWCASE

/* -------------------------------------------------------------------------- */
/* Layout                                                                     */
/* -------------------------------------------------------------------------- */

#define PAGE_FONT (&cgl_font_8x16)
#define PAGE_BAR_H 18

#define COL_BAR CGL_RGB565(24, 28, 40)
#define COL_SEP CGL_RGB565(96, 106, 132)
#define COL_DIM CGL_RGB565(150, 158, 176)
#define COL_WALL CGL_RGB565(120, 130, 160)
#define COL_BALL CGL_COLOR_CREAM
#define COL_PIVOT CGL_CFG_ACCENT_COLOR
#define COL_LINK CGL_RGB565(90, 100, 130)

#define RIGID_X 4
#define RIGID_Y 22
#define RIGID_W (CGL_CFG_SCREEN_W - 8)
#define RIGID_H (CGL_CFG_SCREEN_H - RIGID_Y)

/* The corral, in screen pixels. The 2.5D vertical axis is unused here on purpose:
   this page is about the plane, and a ball that hops would make "is the wall
   working" harder to read, not easier. */
#define WALL_X0 12
#define WALL_X1 308
#define WALL_Y0 96
#define WALL_Y1 164
#define WALL_R 2
#define BALL_R 5

#define PEND_X 250
#define PEND_Y 42
#define PEND_LEN APP_RIGID_PEND_LEN

#define DRAG_X 66
#define DRAG_Y 44
#define DRAG_LEN 20

#define RIGID_STEP_MS 16u /* the framework's reference logical step */

/* -------------------------------------------------------------------------- */
/* The scene                                                                  */
/* -------------------------------------------------------------------------- */

/** Screen pixels -> Q12.4, compile time only (never used on a variable). */
#define Q4(px) ((int16_t)((int32_t)(px) * CGL_PHYS2D_ONE))

/** The four walls, as capsules. A capsule is "every point within `r` of the
    segment", so a wall is a segment along the inside of the box -- the radius is
    what makes it thick, and it is the shape's, not a rendering choice. */
static const cgl_phys2d_capsule_t RIGID_WALLS[APP_RIGID_WALLS] = {
    { Q4(WALL_X0), Q4(WALL_Y0), Q4(WALL_X1), Q4(WALL_Y0), Q4(WALL_R) }, /* top    */
    { Q4(WALL_X0), Q4(WALL_Y1), Q4(WALL_X1), Q4(WALL_Y1), Q4(WALL_R) }, /* bottom */
    { Q4(WALL_X0), Q4(WALL_Y0), Q4(WALL_X0), Q4(WALL_Y1), Q4(WALL_R) }, /* left   */
    { Q4(WALL_X1), Q4(WALL_Y0), Q4(WALL_X1), Q4(WALL_Y1), Q4(WALL_R) }, /* right  */
};

/**
 * Initial velocities of the six balls, in Q12.4 per step. Written as a table rather
 * than generated: a demo whose picture depends on a random seed is a demo nobody
 * can describe in a bug report, and "is the ball where it was last time" is the
 * first question asked of a physics scene.
 */
static const int8_t RIGID_BALL_V[APP_RIGID_BALLS][2] = {
    {  3,  2 }, { -2,  3 }, {  4, -2 }, { -3, -3 }, {  2,  4 }, { -4,  1 },
};

/** Where the balls start, spread along the corral. */
static const int16_t RIGID_BALL_X[APP_RIGID_BALLS] = { 44, 88, 132, 176, 220, 268 };
static const int16_t RIGID_BALL_Y[APP_RIGID_BALLS] = { 116, 140, 122, 148, 130, 144 };

/* -------------------------------------------------------------------------- */
/* Drawing                                                                    */
/* -------------------------------------------------------------------------- */

static void rigid__draw(cgl_widget_t *w, cgl_canvas_t *c)
{
    const app_page_rigid_t *p = (const app_page_rigid_t *)w->user;
    const cgl_phys2d_t *world;
    uint16_t i;

    if (p == NULL)
    {
        return;
    }
    world = &p->world;

    /* Self-clearing (manual 16.1): the viewport is the page's background. */
    cgl_canvas_fill_rect(c, w->frame, CGL_RGB565(14, 16, 22));

    /* --- the links, under everything ------------------------------------------ */
    for (i = 0u; i < (uint16_t)APP_RIGID_LINKS; i++)
    {
        const cgl_phys2d_spring_t *s = cgl_phys2d_spring_at(world, i);

        if ((s == NULL) || (s->a < 0) || (s->b < 0))
        {
            continue;
        }
        cgl_canvas_line(c,
                        cgl_phys2d_to_px(world->body[s->a].x), cgl_phys2d_to_px(world->body[s->a].y),
                        cgl_phys2d_to_px(world->body[s->b].x), cgl_phys2d_to_px(world->body[s->b].y),
                        ((s->flags & (uint16_t)CGL_PHYS2D_SPRING_RIGID) != 0u) ? COL_LINK : COL_DIM);
    }

    /* --- the walls: capsules are drawn as thick lines, because that is what they
            are (a segment plus a radius), not as a rectangle approximation ------ */
    for (i = 0u; i < (uint16_t)APP_RIGID_WALLS; i++)
    {
        const cgl_phys2d_capsule_t *cap = &p->walls[i];

        cgl_canvas_line_thick(c,
                              cgl_phys2d_to_px(cap->x0), cgl_phys2d_to_px(cap->y0),
                              cgl_phys2d_to_px(cap->x1), cgl_phys2d_to_px(cap->y1),
                              (int16_t)(2 * cgl_phys2d_to_px(cap->r)), COL_WALL);
    }

    /* --- the bodies: discs, kinematic ones in the accent colour --------------- */
    for (i = 0u; i < world->count; i++)
    {
        const cgl_phys2d_body_t *b = &world->body[i];
        bool kinematic = ((b->flags & (uint16_t)CGL_PHYS2D_FLAG_KINEMATIC) != 0u);
        int16_t r = cgl_phys2d_to_px(b->r);

        if (r < 1)
        {
            r = 1;
        }
        cgl_canvas_disc(c, cgl_phys2d_to_px(b->x), cgl_phys2d_to_px(b->y), r,
                        kinematic ? COL_PIVOT : COL_BALL);
    }
}

static const cgl_widget_vt_t rigid__view_vt = {
    .type = "rigid_view",
    .draw = rigid__draw,
    .update = NULL,
    .event = NULL,
};

/* -------------------------------------------------------------------------- */
/* Status                                                                     */
/* -------------------------------------------------------------------------- */

/** "TIME x1.00" / "TIME FROZEN" -- Q8 -> x10 fixed point, the same conversion the
    bullet time page's readout uses. */
static void rigid__status(app_page_rigid_t *p)
{
    if (p->scale == 0u)
    {
        cgl_label_set_text(&p->status, "TIME FROZEN  HOLD=BACK");
    }
    else
    {
        cgl_label_set_fixed1(&p->status, "TIME x",
                             (int32_t)(((uint32_t)p->scale * 10u) / (uint32_t)CGL_PHYS2D_TIME_ONE),
                             "  TAP=NEXT");
    }
}

/* -------------------------------------------------------------------------- */
/* Page                                                                       */
/* -------------------------------------------------------------------------- */

static void rigid__build(app_page_rigid_t *p)
{
    cgl_phys2d_spring_t s;
    uint8_t i;

    cgl_phys2d_reset(&p->world);

    /* (1) the balls that live in the corral */
    for (i = 0u; i < (uint8_t)APP_RIGID_BALLS; i++)
    {
        (void)cgl_phys2d_add(&p->world, Q4(RIGID_BALL_X[i]), Q4(RIGID_BALL_Y[i]),
                             (int16_t)(RIGID_BALL_V[i][0] * CGL_PHYS2D_ONE),
                             (int16_t)(RIGID_BALL_V[i][1] * CGL_PHYS2D_ONE),
                             Q4(BALL_R), 0u);
    }

    /* (2) the pendulum: a kinematic pivot, and a body joined to it by a **rigid**
           link with a tangential velocity. The link is what makes it a pendulum
           rather than a ball on a string: the constraint is solved positionally
           every step, so the length holds to the pixel and the axial velocity is
           projected out (otherwise the body spirals outwards and stops at the end
           of the arm -- see cgl_phys2d.c's note on the constraint pass). */
    (void)cgl_phys2d_add(&p->world, Q4(PEND_X), Q4(PEND_Y), 0, 0, Q4(3),
                         (uint16_t)CGL_PHYS2D_FLAG_KINEMATIC);
    (void)cgl_phys2d_add(&p->world, Q4(PEND_X), Q4(PEND_Y + PEND_LEN),
                         Q4(3), 0, Q4(BALL_R), 0u);
    s.a = (int16_t)APP_RIGID_I_PIVOT;
    s.b = (int16_t)APP_RIGID_I_BOB;
    s.rest = Q4(PEND_LEN);
    s.k_q8 = 0u;
    s.damp_q8 = 0u;
    s.flags = (uint8_t)CGL_PHYS2D_SPRING_RIGID;
    (void)cgl_phys2d_spring_add(&p->world, &s);

    /* (3) the drag group: a swept kinematic pivot and a body on a **soft** spring.
           This is the grab-and-drag recipe from the manual's 25.5 -- a spring to a
           kinematic anchor whose position is the pointer -- with the pointer coming
           from the page instead of from a finger. */
    (void)cgl_phys2d_add(&p->world, Q4(DRAG_X), Q4(DRAG_Y), 0, 0, Q4(3),
                         (uint16_t)CGL_PHYS2D_FLAG_KINEMATIC);
    (void)cgl_phys2d_add(&p->world, Q4(DRAG_X), Q4(DRAG_Y + DRAG_LEN), 0, 0, Q4(BALL_R), 0u);
    s.a = (int16_t)APP_RIGID_I_DRAG_A;
    s.b = (int16_t)APP_RIGID_I_DRAG_B;
    s.rest = Q4(DRAG_LEN);
    s.k_q8 = 112u;  /* 0.44: soft enough to lag behind the pivot, which is the feel */
    s.damp_q8 = 48u;
    s.flags = 0u;
    (void)cgl_phys2d_spring_add(&p->world, &s);

    /* (4) the walls. Capsules are independent of the bodies -- they reference no
           index -- so the order here is free, which is why this page can add them
           after the bodies and still be reading the intended scene. */
    for (i = 0u; i < (uint8_t)APP_RIGID_WALLS; i++)
    {
        p->walls[i] = RIGID_WALLS[i];
        (void)cgl_phys2d_capsule_add(&p->world, &p->walls[i]);
    }

    p->scale = (uint16_t)CGL_PHYS2D_TIME_ONE;
    p->frozen = 0u;
    cgl_phys2d_set_time_scale(&p->world, p->scale);
    p->step = 0u;
}

static void rigid__create(cgl_page_t *page)
{
    app_page_rigid_t *p = (app_page_rigid_t *)page;
    cgl_rect_t screen = cgl_rect(0, 0, (int16_t)(CGL_CFG_SCREEN_W - 1), (int16_t)(CGL_CFG_SCREEN_H - 1));

    cgl_panel_init(&p->root, "rigid.root", screen, CGL_CFG_BG_COLOR, CGL_CFG_BG_COLOR);
    p->root.base.flags |= CGL_WF_CLIP;
    cgl_page_set_root(page, &p->root.base);

    cgl_panel_init(&p->top_bar, "rigid.top_bar",
                  cgl_rect_wh(0, 0, CGL_CFG_SCREEN_W, PAGE_BAR_H), COL_BAR, COL_BAR);
    cgl_panel_init(&p->top_sep, "rigid.top_sep",
                  cgl_rect_wh(0, PAGE_BAR_H, CGL_CFG_SCREEN_W, 1), COL_SEP, COL_SEP);
    cgl_label_init(&p->title, "rigid.title", cgl_rect_wh(6, 0, 110, PAGE_BAR_H),
                  PAGE_FONT, "Rigid 2D", CGL_CFG_FG_COLOR, COL_BAR, false);
    cgl_label_init(&p->status, "rigid.status", cgl_rect_wh(116, 0, 198, PAGE_BAR_H),
                  PAGE_FONT, "TIME x1.0", COL_DIM, COL_BAR, false);
    cgl_label_set_align(&p->status, CGL_ALIGN_RIGHT);

    cgl_widget_init(&p->view, &rigid__view_vt, "rigid.view",
                    cgl_rect_wh(RIGID_X, RIGID_Y, RIGID_W, RIGID_H));
    p->view.user = (void *)p;

    cgl_widget_add_child(&p->root.base, &p->top_bar.base);
    cgl_widget_add_child(&p->root.base, &p->top_sep.base);
    cgl_widget_add_child(&p->root.base, &p->title.base);
    cgl_widget_add_child(&p->root.base, &p->status.base);
    cgl_widget_add_child(&p->root.base, &p->view);

    rigid__build(p);
    rigid__status(p);
}

/**
 * Put the pendulum back at its starting pose and give it its tangential velocity
 * again.
 *
 * Why a demo has to do this, and why it is not a bug: a rigid link here is a
 * **one-pass positional projection**, and a projection costs energy. Each step the
 * integrator moves the body along its tangent, which lengthens the radius by
 * `v^2 / (2 r)`; the constraint pulls it back, and the work that pull does is not
 * given back. The swing therefore decays -- measurably, and not slowly: with a 28 px
 * arm and 3 px/step it is down to a third of its amplitude within about 800 steps
 * (the regression test asserts the fresh amplitude and the length, and this is the
 * number the page works around).
 *
 * The alternative would be an iterative solver or a velocity-level constraint, i.e. a
 * different module budget. A *scene* that wants a perpetual pendulum re-energises it,
 * which is exactly what this is -- and writing down the reason is what stops the next
 * reader from "fixing" the constraint to chase a symptom.
 */
static void rigid__relaunch(app_page_rigid_t *p)
{
    cgl_phys2d_body_t *bob = &p->world.body[APP_RIGID_I_BOB];

    bob->x = Q4(PEND_X);
    bob->y = Q4(PEND_Y + PEND_LEN);
    bob->vx = Q4(3);
    bob->vy = 0;
}

static void rigid__step(cgl_page_t *page, uint32_t step_ms)
{
    app_page_rigid_t *p = (app_page_rigid_t *)page;
    int16_t x;

    (void)step_ms;

    /* * The world gets **one logical step of scaled time** per logical step. That is
       the whole difference between `cgl_phys2d_step()` and `cgl_phys2d_advance()`:
       `step()` would ignore the time scale entirely (it is the call a caller that
       stands between its own per-step work has to wrap), whereas `advance()` is the
       frame whose fraction the scale decides.
       Reading it the other way round -- calling `advance()` once per *frame* -- is
       also correct and is what a variable-frame-rate page wants; this page is on the
       fixed-step slot, so it advances one step. */
    (void)cgl_phys2d_advance(&p->world);
    p->step++;

    /* A fresh swing every 5 s (see rigid__relaunch() for why the swing decays). */
    if ((p->step % 300u) == 0u)
    {
        rigid__relaunch(p);
    }

    /* The swept pivot of the drag group: a triangle wave across the left third of
       the panel, which is what "the pointer moved" looks like without a pointer. */
    {
        uint32_t phase = p->step % 240u;
        int16_t dx = (int16_t)((phase < 120u) ? phase : (240u - phase));

        x = (int16_t)(18 + (dx / 2)); /* 18 .. 78 */
    }
    if (p->world.count > (uint16_t)APP_RIGID_I_DRAG_A)
    {
        /* Moving a KINEMATIC body is a position write: it takes no impulses and no
           constraint can move it, which is exactly why it can stand for a pointer. */
        p->world.body[APP_RIGID_I_DRAG_A].x = (int16_t)(x * CGL_PHYS2D_ONE);
    }

    cgl_widget_invalidate(&p->view);
}

static void rigid__resume(cgl_page_t *page, cgl_page_t *from)
{
    (void)from;
    /* Coming back to a page whose world is still stepping: nothing to do, the scene
       never stopped. Declared so the intent is visible (an empty callback is a
       statement, an absent one is an accident). */
    rigid__status((app_page_rigid_t *)page);
}

static bool rigid__event(cgl_page_t *page, const cgl_event_t *ev)
{
    static const uint16_t SCALES[APP_RIGID_SCALES] = {
        (uint16_t)CGL_PHYS2D_TIME_ONE, (uint16_t)(CGL_PHYS2D_TIME_ONE / 2u),
        (uint16_t)(CGL_PHYS2D_TIME_ONE / 4u), 0u
    };
    app_page_rigid_t *p = (app_page_rigid_t *)page;
    uint8_t i;

    if ((ev->kind != (uint8_t)CGL_EV_KEY_UP) && (ev->kind != (uint8_t)CGL_EV_KEY_DOWN))
    {
        return false; /* KEY_LONG is left alone, so "hold" still means "back" */
    }
    if (ev->kind == (uint8_t)CGL_EV_KEY_DOWN)
    {
        return false; /* act on the release, like every other page here */
    }

    for (i = 0u; i < (uint8_t)APP_RIGID_SCALES; i++)
    {
        if (p->scale == SCALES[i])
        {
            break;
        }
    }
    p->scale = SCALES[(i + 1u) % (uint8_t)APP_RIGID_SCALES];
    p->frozen = (uint8_t)((p->scale == 0u) ? 1u : 0u);
    /* `set_time_scale()` clamps above real time and counts it (it is a slow-motion
       knob, not a fast-forward one); every value in the table is at or below
       CGL_PHYS2D_TIME_ONE, so nothing is refused here. */
    cgl_phys2d_set_time_scale(&p->world, p->scale);
    rigid__status(p);
    return true;
}

static const cgl_page_vt_t rigid__vt = {
    .type = "page_rigid",
    .on_create = rigid__create,
    .on_destroy = NULL,
    .on_enter = NULL,
    .on_exit = NULL,
    .on_pause = NULL,
    .on_resume = rigid__resume,
    .on_step = rigid__step,
    .on_frame = NULL,
    .on_event = rigid__event,
};

void app_page_rigid_attach(cgl_page_t *page, const cgl_page_ctx_t *ctx)
{
    app_page_rigid_t *p = (app_page_rigid_t *)page;

    cgl_page_init(page, &rigid__vt, "rigid", (void *)ctx);
    p->screen = (ctx != NULL) ? ctx->screen : NULL;
    p->links = ((ctx != NULL) ? (app_links_t *)ctx->app : NULL);
    (void)RIGID_STEP_MS;
}

#else /* !APP_FX_SHOWCASE */

void app_page_rigid_attach(cgl_page_t *page, const cgl_page_ctx_t *ctx)
{
    (void)page;
    (void)ctx;
}

#endif /* APP_FX_SHOWCASE */
