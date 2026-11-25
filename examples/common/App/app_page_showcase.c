// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    app_page_showcase.c
  * @brief   Showcase submenu. See app_page_showcase.h for why it exists and what
  *          the two transition halves it demonstrates are.
  ******************************************************************************
  */
#include "app_page_showcase.h"

#include <cytgl/cytgl_config.h>

#include "board_key.h" /* BOARD_KEY_LONG_MS: what "a tap" is (see showcase__event) */

#if APP_FX_SHOWCASE

/* The three pages, for their **definitions**: this translation unit is the one that
   turns a link into a page pointer (`&l->gallery->base`), so it needs the complete
   types. They arrive here rather than through the header because the header would
   then have to include all three, and its only other user (app_ui.c) already has
   them. */
#include "app_page_gallery.h"
#include "app_page_fx.h"
#include "app_page_rigid.h"
#include "app_page_image.h"

#define PAGE_FONT (&cgl_font_8x16)
#define PAGE_BAR_H 18

#define COL_BAR CGL_RGB565(24, 28, 40)
#define COL_SEP CGL_RGB565(96, 106, 132)
#define COL_DIM CGL_RGB565(150, 158, 176)

#define SHOW_X 6
#define SHOW_Y 24
#define SHOW_W (CGL_CFG_SCREEN_W - 12)
#define SHOW_H 112

/** The composed transition this page uses to open a demo: slide **and** fade, which
    is the combination a descriptor buys (there has been no `CGL_TRANS_*` value for
    "slide from the right while the whole screen dips through the background"). */
static const cgl_page_trans_spec_t SHOWCASE_ENTER = {
    .trans = (uint8_t)CGL_TRANS_SLIDE_LEFT,
    .fade = (uint8_t)CGL_FADE_THROUGH,
    .ease = (uint8_t)CGL_EASE_OUT_CUBIC,
    .dur_ms = 260u,
};

static const cgl_list_item_t SHOWCASE_ITEMS[APP_SHOWCASE_ROWS] = {
    { "Gallery: widgets + effects", NULL },
    { "Particles + gestures", NULL },
    { "Rigid bodies: walls & links", NULL },
#if APP_FX_IMAGE
    /* The image page, last so the tour reaches it after the three that were here
       first -- the cursor advances one entry per return (showcase__resume). */
    { "Images: 4 formats + sprite", NULL },
#endif
};

/** The page each entry opens, read from `ctx->app` at activation time -- so a build
    that somehow lost one of them shows an entry that does nothing rather than
    crashing (the same rule the main menu follows). */
static cgl_page_t *showcase__target(const app_page_showcase_t *p, uint16_t index)
{
    const app_links_t *l = p->links;

    if (l == NULL)
    {
        return NULL;
    }
    switch (index)
    {
    case 0u:
        return (l->gallery != NULL) ? &l->gallery->base : NULL;
    case 1u:
        return (l->fx != NULL) ? &l->fx->base : NULL;
    case 2u:
        return (l->rigid != NULL) ? &l->rigid->base : NULL;
#if APP_FX_IMAGE
    case 3u:
        return (l->image != NULL) ? &l->image->base : NULL;
#endif
    default:
        return NULL;
    }
}

/**
 * Move the cursor `delta` rows, **wrapping**.
 *
 * Wrapping rather than `cgl_list_move()`, which clamps: the list clamps on purpose --
 * a list of a thousand rows must not jump to the top on one key -- but this list is
 * three or four entries and the last one is a real destination. Clamping here would
 * make the final entry unreachable and turn a short list into one that can only be
 * driven forwards.
 */
static void showcase__move_cursor(app_page_showcase_t *p, int delta)
{
    const int n = (int)APP_SHOWCASE_ROWS;
    int next = (int)cgl_list_selected(&p->list) + delta;

    while (next < 0)
    {
        next += n;
    }
    cgl_list_select(&p->list, (uint16_t)(next % n));
}

static void showcase__enter_selected(app_page_showcase_t *p)
{
    cgl_page_t *target = showcase__target(p, cgl_list_selected(&p->list));

    if ((target == NULL) || (p->base.nav == NULL))
    {
        return;
    }
    /* The descriptor **and** the fade channel, in one call: this is the whole point
       of `cgl_page_nav_request_spec()` -- everything about this one navigation,
       without touching the navigator's per-class tables (which would change every
       slide everywhere). */
    (void)cgl_page_nav_request_spec(p->base.nav, CGL_NAV_PUSH, target, &SHOWCASE_ENTER, NULL);
}

static void showcase__create(cgl_page_t *page)
{
    app_page_showcase_t *p = (app_page_showcase_t *)page;
    cgl_rect_t screen = cgl_rect(0, 0, (int16_t)(CGL_CFG_SCREEN_W - 1), (int16_t)(CGL_CFG_SCREEN_H - 1));

    cgl_panel_init(&p->root, "show.root", screen, CGL_CFG_BG_COLOR, CGL_CFG_BG_COLOR);
    p->root.base.flags |= CGL_WF_CLIP;
    cgl_page_set_root(page, &p->root.base);

    cgl_panel_init(&p->top_bar, "show.top_bar",
                  cgl_rect_wh(0, 0, CGL_CFG_SCREEN_W, PAGE_BAR_H), COL_BAR, COL_BAR);
    cgl_panel_init(&p->top_sep, "show.top_sep",
                  cgl_rect_wh(0, PAGE_BAR_H, CGL_CFG_SCREEN_W, 1), COL_SEP, COL_SEP);
    cgl_label_init(&p->title, "show.title", cgl_rect_wh(6, 0, 130, PAGE_BAR_H),
                  PAGE_FONT, "Showcase", CGL_CFG_FG_COLOR, COL_BAR, false);
    cgl_label_init(&p->hint, "show.hint", cgl_rect_wh(150, 0, 164, PAGE_BAR_H),
                  PAGE_FONT, "TAP=MOVE 2X=OPEN", COL_SEP, COL_BAR, false);
    cgl_label_set_align(&p->hint, CGL_ALIGN_RIGHT);

    cgl_label_init(&p->footer, "show.footer",
                  cgl_rect_wh(SHOW_X, (int16_t)(SHOW_Y + SHOW_H + 4), SHOW_W, 16),
                  PAGE_FONT, "tap moves, double tap opens, hold leaves", COL_DIM,
                  CGL_CFG_BG_COLOR, false);

    cgl_list_init(&p->list, "show.list", cgl_rect_wh(SHOW_X, SHOW_Y, SHOW_W, SHOW_H), PAGE_FONT,
                  CGL_RGB565(22, 26, 36), CGL_COLOR_CREAM,
                  CGL_CFG_ACCENT_COLOR, CGL_RGB565(20, 22, 30), COL_SEP);
    cgl_list_set_row_height(&p->list, 22u);
    cgl_list_set_items(&p->list, SHOWCASE_ITEMS, (uint16_t)APP_SHOWCASE_ROWS);
    cgl_list_select(&p->list, 0u);
    /* Consistent with the cursor: the first double tap opens entry 0, not "one
       above wherever the cursor happens to be". */
    p->tap_prev = 0u;

    cgl_widget_add_child(&p->root.base, &p->top_bar.base);
    cgl_widget_add_child(&p->root.base, &p->top_sep.base);
    cgl_widget_add_child(&p->root.base, &p->title.base);
    cgl_widget_add_child(&p->root.base, &p->hint.base);
    cgl_widget_add_child(&p->root.base, &p->list.base);
    cgl_widget_add_child(&p->root.base, &p->footer.base);
}

/**
 * Coming back from a demo: the cursor stays **where the user put it**.
 *
 * It used to advance by one on every return, because with the old one-gesture design
 * ("a tap opens") there was no way to reach a row and the auto-advance was the only
 * thing making the list navigable. Now that a tap moves the cursor, a page that moves
 * the selection by itself is just a page the user cannot predict.
 */
static void showcase__resume(cgl_page_t *page, cgl_page_t *from)
{
    (void)page;
    (void)from;
}

static bool showcase__event(cgl_page_t *page, const cgl_event_t *ev)
{
    app_page_showcase_t *p = (app_page_showcase_t *)page;

    switch (ev->kind)
    {
    case CGL_EV_KEY_REPEAT:
        showcase__move_cursor(p, +1);
        return true;

    case CGL_EV_KEY_UP:
        if (ev->hold_ms < BOARD_KEY_LONG_MS)
        {
            /* Remember where the cursor was **before** this tap moved it.
               A double tap reaches this page as DOWN, UP, DOWN, DOUBLE, so by the
               time DOUBLE arrives the cursor has already advanced once -- and the
               entry the user aimed at is the one they were on *before* the first
               half of their own gesture. Opening the live selection here would open
               the row below the one that was tapped.

               Recorded on the UP rather than the DOWN because the UP is what moves
               the cursor: "the selection as of the last move" is exactly the value
               DOUBLE needs, it needs no timeout to expire, and a lone tap simply
               leaves a stale value behind that nothing reads. */
            p->tap_prev = (uint8_t)cgl_list_selected(&p->list);
            showcase__move_cursor(p, +1);
        }
        return true;

    case CGL_EV_KEY_DOUBLE:
        /* A double tap is **one** event with no `CGL_EV_KEY_UP` in front of it and
           no `CGL_EV_BACK` behind it (see `port__poll_input()` in the board's
           cgl_port.c). That is the whole reason it can mean "open" at any depth: a
           long press cannot, because the BACK the port posts behind `KEY_LONG` is
           answered by the navigator before any page is asked, so the push this would
           have made is taken away again in the same input drain. Nothing follows a
           DOUBLE, so nothing undoes it. */
        cgl_list_select(&p->list, p->tap_prev);
        showcase__enter_selected(p);
        return true;

    case CGL_EV_BACK:
        /* The port posts a `CGL_EV_BACK` behind every long press, and this page no
           longer consumes `KEY_LONG` -- so a hold is "leave", exactly as on every
           other page in this application, and at depth > 1 the navigator has already
           popped before reaching this line.

           This case is only reachable when the submenu is the **root** of the stack,
           where there is nowhere to go back to. Swallowing it is the honest answer. */
        return true;

    default:
        return false;
    }
}

static const cgl_page_vt_t showcase__vt = {
    .type = "page_showcase",
    .on_create = showcase__create,
    .on_destroy = NULL,
    .on_enter = NULL,
    .on_exit = NULL,
    .on_pause = NULL,
    .on_resume = showcase__resume,
    .on_step = NULL,
    .on_frame = NULL,
    .on_event = showcase__event,
};

void app_page_showcase_attach(cgl_page_t *page, const cgl_page_ctx_t *ctx)
{
    app_page_showcase_t *p = (app_page_showcase_t *)page;

    cgl_page_init(page, &showcase__vt, "showcase", (void *)ctx);
    p->screen = (ctx != NULL) ? ctx->screen : NULL;
    p->links = ((ctx != NULL) ? (app_links_t *)ctx->app : NULL);
}

#else /* !APP_FX_SHOWCASE */

void app_page_showcase_attach(cgl_page_t *page, const cgl_page_ctx_t *ctx)
{
    (void)page;
    (void)ctx;
}

#endif /* APP_FX_SHOWCASE */
