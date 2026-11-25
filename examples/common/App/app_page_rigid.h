// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    app_page_rigid.h
  * @brief   Rigid bodies: static capsules as walls, distance constraints as links,
  *          the world's own time scale, and the "drag with a spring" recipe.
  *
  *  The four things this page is here to show
  *  ----------------------------------------
  *  1. **Capsules are walls that never enter the broad phase.** The corral is four
  *     capsules; the six balls inside bounce off them. Nothing else in the scene
  *     provides a wall, and the world's own bounds are 40 px outside the panel --
  *     so if the barrier pass did not work, the balls would simply leave.
  *  2. **A rigid link is a distance constraint solved positionally.** The pendulum
  *     is a kinematic pivot plus one body joined by `CGL_PHYS2D_SPRING_RIGID`, given
  *     a tangential velocity at birth: it orbits instead of falling, which is what
  *     "the link also projects out the axial velocity" buys (without it the body
  *     drifts outwards and stops at the end of the arm).
  *  3. **The world has its own clock.** One key press cycles the time scale through
  *     x1 -> x0.5 -> x0.25 -> FROZEN, and the whole scene obeys -- including the
  *     pendulum, which is the thing the eye can actually read.
  *  4. **Drag = a spring to a kinematic anchor whose position is the pointer.** The
  *     second small group (a pivot a ball hangs from) has its pivot **swept
  *     left and right by the page**, and the ball follows it. That *is* the
  *     grab-and-drag recipe of the manual's 25.5 -- the only difference on a board
  *     with a panel is that the pointer position comes from a finger instead of
  *     from a script. It needs no API of its own, which is the point of showing it
  *     here rather than adding one.
  *
  *  Why one key is enough
  *  ---------------------
  *  There is no touch panel on either board (see board_key.h). The scene is
  *  therefore *self-animating* -- the balls are born with velocity, the pendulum is
  *  born with tangential velocity, the drag pivot sweeps -- and the key does the one
  *  thing a viewer actually wants to control here: how fast time runs.
  ******************************************************************************
  */
#ifndef APP_PAGE_RIGID_H
#define APP_PAGE_RIGID_H

#include <cytgl/cgl_types.h>
#include <cytgl/cgl_page.h>
#include <cytgl/cgl_panel.h>
#include <cytgl/cgl_label.h>
#include <cytgl/cgl_screen.h>

#include <ext/cgl_phys2d.h>

#include "app_ctx.h"
#include "app_fx_config.h"

/** Balls bouncing inside the capsule corral. */
#define APP_RIGID_BALLS 6
/** Capsules: the four walls of the corral. */
#define APP_RIGID_WALLS 4
/** Constraints: the pendulum's rigid link and the drag group's soft spring. */
#define APP_RIGID_LINKS 2

/** Time scales the key cycles through, Q8. 0 is a legal scale and means "frozen". */
#define APP_RIGID_SCALES 4

/** The pendulum's arm length in pixels. Published because the page's *reason* for
    existing is that this length is held, and the regression test checks exactly
    that: it needs the number, not a copy of it. */
#define APP_RIGID_PEND_LEN 28

/** Body indices this page relies on being in a fixed order. Named, because a spring
    references two indices and "which body is 7" is exactly the kind of thing that
    silently becomes the wrong one after an edit. */
#define APP_RIGID_I_PIVOT 6  /**< the pendulum's kinematic pivot     */
#define APP_RIGID_I_BOB 7    /**< the body that orbits it            */
#define APP_RIGID_I_DRAG_A 8 /**< the swept pivot of the drag group  */
#define APP_RIGID_I_DRAG_B 9 /**< the body that follows it           */

typedef struct app_page_rigid
{
    cgl_page_t base; /**< <- must be the first member */

    cgl_screen_t *screen;
    app_links_t *links;

    cgl_panel_t root;
    cgl_panel_t top_bar;
    cgl_panel_t top_sep;

    cgl_label_t title;
    cgl_label_t status;

    /** The world. 13 KB of it, which is why this page is on the big board only --
        `APP_FX_SHOWCASE` is what keeps the bytes out of the small one. */
    cgl_phys2d_t world;
    /** The same geometry the world was given, kept for drawing: a capsule is a
        segment and a body is a disc, and neither is a widget. */
    cgl_phys2d_capsule_t walls[APP_RIGID_WALLS];

    cgl_widget_t view; /**< `rigid__draw()` paints the whole world          */
    uint32_t step;     /**< logical steps run, for the sweeping pivot        */
    uint16_t scale;    /**< current time scale, Q8                           */
    uint8_t frozen;    /**< 1 when the scale is 0 (the status line says so)  */
} app_page_rigid_t;

/** Create the page (registration only; see `cgl_page_ctx_t` and app_ctx.h). */
void app_page_rigid_attach(cgl_page_t *page, const cgl_page_ctx_t *ctx);

#endif /* APP_PAGE_RIGID_H */
