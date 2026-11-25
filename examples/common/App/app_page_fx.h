// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    app_page_fx.h
  * @brief   Particles + gestures: the screen-space emitter, a vertical sky ramp,
  *          the soft glow, and a gesture recogniser closing the loop into a burst.
  *
  *  Why the finger is scripted
  *  -------------------------
  *  This board has **no touch panel** (see board_key.h -- one key, PC13). That does
  *  not make the gesture recogniser undemonstrable: `cgl_touch` is fed *events*, and
  *  it cannot tell a real panel from a script. So this page drives it from a small
  *  recorded finger -- tap, slow drag, fast flick -- and the status line names what
  *  came out. It is a demonstration of the *recogniser*, honestly labelled; on a
  *  board with a panel the identical `cgl_touch_feed()` calls take the panel's
  *  events and the script disappears.
  *
  *  The loop it closes
  *  ------------------
  *      scripted finger -> cgl_touch -> TAP callback -> cgl_emitter_emit()
  *                      -> particles in the pool -> cgl_emitter_view_draw_band()
  *
  *  i.e. every new capability of this round in one picture, and the burst lands
  *  **where the tap landed** (the recogniser reports the press point, and the
  *  emitter's origin is moved to it), which is the part that is easy to get wrong.
  *
  *  A note on the frame budget, since this page is the heaviest in the project
  *  ---------------------------------------------------------------------------
  *  Three emitters over the whole viewport means the page damages all 38 viewport
  *  bands every step, so it is **bus bound**: 49 173 pixels a frame is 12.7 ms of
  *  panel traffic at 62 MBits/s (see `tests/perf_host_test.c`), out of a 16.6 ms
  *  budget. That is a deliberate cost for a full-screen effect, and it is affordable
  *  **only because the CPU side is not**: the backdrop used to be a full-viewport
  *  radial ramp, which is one square root, one division and one ramp walk *per pixel*
  *  *per band* -- 1.4-2.2 ms a frame on a host core in the steady state and ~130 ms a
  *  frame under the POP transition's suction warp. The vertical ramp below costs a
  *  ramp sample per row instead, and the radial painter is on the gallery's card where
  *  its area is 1/8 of a screen.
  ******************************************************************************
  */
#ifndef APP_PAGE_FX_H
#define APP_PAGE_FX_H

#include <cytgl/cgl_types.h>
#include <cytgl/cgl_page.h>
#include <cytgl/cgl_panel.h>
#include <cytgl/cgl_label.h>
#include <cytgl/cgl_touch.h>
#include <cytgl/cgl_gradient.h>
#include <cytgl/cgl_screen.h>

#include <ext/cgl_emitter.h>
#include <ext/cgl_emitter_view.h>

#include "app_ctx.h"
#include "app_fx_config.h"

/**
 * A widget that owns no state but a pointer, and paints one band of an emitter's
 * pool.
 *
 * It deliberately **does not clear its frame**, which is the one place this page
 * breaks the "a widget fills its own frame" rule -- and it is not a mistake: a
 * particle layer is an *overlay*. The backdrop widget below it covers exactly the
 * same pixels and is drawn first in the same band pass, so every pixel it touches
 * already has a value; clearing would erase the backdrop. (`cgl_shadow` is the
 * framework's other overlay and works the same way.)
 */
typedef struct
{
    cgl_widget_t base;   /**< <- must be first (the widget recipe, manual 16.1) */
    cgl_emitter_t *em;   /**< borrowed: the page owns the storage               */
} app_fx_layer_t;

/** One step of the recorded finger: sit at (x, y) for `steps` logical steps, posting
    `kind` once at the beginning. */
typedef struct
{
    int16_t x;
    int16_t y;
    uint8_t kind;  /**< cgl_event_kind_t (CGL_EV_TOUCH_*)  */
    uint8_t steps; /**< logical steps to stay here           */
} app_fx_finger_step_t;

typedef struct app_page_fx
{
    cgl_page_t base; /**< <- must be the first member */

    cgl_screen_t *screen;
    app_links_t *links;

    cgl_panel_t root;
    cgl_panel_t top_bar;
    cgl_panel_t top_sep;

    cgl_label_t title;
    cgl_label_t status;

    /* --- the backdrop: the sky ramp, the heat glow and the scripted finger ---- */
    cgl_gradient_t sky;    /**< vertical: dark at the top, warm at the flame's base */
    cgl_widget_t backdrop; /**< `fx__backdrop_draw` reads this page's finger position */

    /* --- three emitters, three answers --------------------------------------- */
    cgl_emitter_storage_t fire_store;
    cgl_emitter_t *fire;   /**< a sustained flame: a rate, a rectangular source */
    app_fx_layer_t fire_layer;

    cgl_emitter_storage_t spark_store;
    cgl_emitter_t *spark;  /**< a fountain that sweeps: a second descriptor, drawn as glows */
    app_fx_layer_t spark_layer;

    cgl_emitter_storage_t burst_store;
    cgl_emitter_t *burst;  /**< rate 0: only ever fires from `cgl_emitter_emit()` */
    app_fx_layer_t burst_layer;

    /* --- the recogniser ------------------------------------------------------ */
    cgl_touch_t touch;
    uint8_t finger_idx;  /**< the script's cursor              */
    uint8_t finger_left; /**< steps left in the current entry  */
    uint32_t ms;         /**< the page's own millisecond clock, advanced by step_ms */
    int16_t finger_x;    /**< where the scripted finger is     */
    int16_t finger_y;
    uint8_t gesture;     /**< last gesture recognised (cgl_gesture_t)          */
    uint32_t taps;       /**< taps seen: a HUD readout, and the burst counter  */
} app_page_fx_t;

/** Create the page (registration only; see `cgl_page_ctx_t` and app_ctx.h). */
void app_page_fx_attach(cgl_page_t *page, const cgl_page_ctx_t *ctx);

#endif /* APP_PAGE_FX_H */
