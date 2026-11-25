// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    app_page_gallery.c
  * @brief   Gallery page: layout engine + gradient / soft-edge / blur painters +
  *          the five new widgets, laid out by `cgl_layout` and driven by one key.
  *
  *  See app_page_gallery.h for what the page is for, why it is behind
  *  `APP_FX_SHOWCASE`, and how the single key is split between "tap" and "hold".
  ******************************************************************************
  */
#include "app_page_gallery.h"

#include <cytgl/cytgl_config.h>

#include "board_key.h" /* BOARD_KEY_LONG_MS: what "a tap" is (see gallery__event) */

#if APP_FX_SHOWCASE

/* -------------------------------------------------------------------------- */
/* Layout constants                                                           */
/* -------------------------------------------------------------------------- */

#define PAGE_FONT (&cgl_font_8x16)
#define PAGE_BAR_H 18

#define COL_BAR CGL_RGB565(24, 28, 40)
#define COL_SEP CGL_RGB565(96, 106, 132)
#define COL_CARD_BG CGL_RGB565(30, 34, 46)
#define COL_TRACK CGL_RGB565(52, 58, 74)

#define GALLERY_X 4
#define GALLERY_Y 22
#define GALLERY_LIST_W 140
#define GALLERY_COL_X 148
#define GALLERY_COL_W 169
#define GALLERY_H 146

/* Heights of the five slots of the right column. The widgets keep these sizes;
   `cgl_layout_stack()` decides only **where** they end up -- getting "five slots,
   four gaps, 146 px" right by hand is exactly the arithmetic the layout engine
   exists to own. */
#define GALLERY_CARD_H 50
#define GALLERY_SLIDER_H 16
#define GALLERY_TOGGLE_H 18
#define GALLERY_BUTTON_H 20
#define GALLERY_ICONS_H 22

/* -------------------------------------------------------------------------- */
/* Assets: three 8x8 1-bit masks                                              */
/*                                                                            */
/* Stored exactly the way `cgl_font_t` is -- one bit per pixel, row major, bit 0  */
/* of each byte the LEFT-most pixel -- which is the convention `cgl_icon` and the */
/* font share on purpose (one baker, one reader). Each row carries its ASCII art  */
/* as a comment, because a mask read with the bit order backwards is a mirrored   */
/* glyph and nothing else in the code would notice.                              */
/* -------------------------------------------------------------------------- */

static const uint8_t MASK_FRAME[8] = {
    0xFFu, /* ######## */
    0x81u, /* #......# */
    0x81u, /* #......# */
    0x81u, /* #......# */
    0x81u, /* #......# */
    0x81u, /* #......# */
    0x81u, /* #......# */
    0xFFu, /* ######## */
};
static const uint8_t MASK_ARROW[8] = {
    0x18u, /* ...##... */
    0x18u, /* ...##... */
    0x18u, /* ...##... */
    0xFFu, /* ######## */
    0x7Eu, /* .######. */
    0x3Cu, /* ..####.. */
    0x18u, /* ...##... */
    0x00u, /* ........ */
};
static const uint8_t MASK_CROSS[8] = {
    0x81u, /* #......# */
    0x42u, /* .#....#. */
    0x24u, /* ..#..#.. */
    0x18u, /* ...##... */
    0x18u, /* ...##... */
    0x24u, /* ..#..#.. */
    0x42u, /* .#....#. */
    0x81u, /* #......# */
};

static const cgl_icon_mask_t ICON_FRAME = { 8u, 8u, 8u, MASK_FRAME };
static const cgl_icon_mask_t ICON_ARROW = { 8u, 8u, 8u, MASK_ARROW };
static const cgl_icon_mask_t ICON_CROSS = { 8u, 8u, 8u, MASK_CROSS };

/* -------------------------------------------------------------------------- */
/* The card: one widget, four painters                                        */
/* -------------------------------------------------------------------------- */

static void gallery__paint(cgl_widget_t *w, cgl_canvas_t *c)
{
    const app_gallery_paint_t *p = (const app_gallery_paint_t *)w;
    const cgl_rect_t r = w->frame;
    const int16_t half = (int16_t)(cgl_rect_width(r) / 2);

    /* Self-clearing: a widget fills its own frame -- there is no previous frame to
       compare against (manual 16.1). */
    cgl_canvas_fill_rect(c, r, COL_CARD_BG);

    switch (p->mode)
    {
    case 0u:
        cgl_canvas_fill_rect_gradient_stops(c, r, &p->ramp);
        break;

    case 1u:
        /* The soft edge is the effect: the same card, painted with a coverage ramp
           instead of a hard border. `feather` 10 on a 50 px card is deliberately
           wide enough to read as "soft" rather than as "antialiased". */
        cgl_canvas_fill_rect_soft(c, r, 10u, CGL_COLOR_AMBER, 256u);
        cgl_canvas_fill_rect_soft(c, cgl_rect_wh((int16_t)(r.x0 + 8), (int16_t)(r.y0 + 18),
                                                 (int16_t)(cgl_rect_width(r) - 16), 14),
                                  5u, CGL_RGB565(120, 60, 200), 220u);
        break;

    case 2u:
        /* The in-band box blur: it averages the pixels **already in the canvas**,
           so on the left half it blurs the ramp that was just drawn. The right half
           keeps its hard ramp and the divider marks the seam, which is the whole
           comparison. The blur is exact along x and truncated along y (the band is
           four rows tall), which the module counts in `cgl_blur_band_clipped()`. */
        cgl_canvas_fill_rect_gradient_stops(c, r, &p->ramp);
        cgl_canvas_box_blur(c, cgl_rect(r.x0, r.y0, (int16_t)(r.x0 + half), r.y1), 4u);
        cgl_canvas_vline(c, (int16_t)(r.x0 + half), r.y0, r.y1, COL_SEP);
        break;

    default:
        /* Radial ramp plus two soft haloes: `cgl_gradient`'s other primitive and
           `cgl_blur`'s analytic soft disc, which is what a "glow" is. */
        cgl_canvas_disc_gradient(c, (int16_t)(r.x0 + half), (int16_t)(r.y0 + (cgl_rect_height(r) / 2)),
                                 22, CGL_COLOR_CREAM, CGL_RGB565(40, 20, 90));
        cgl_canvas_disc_soft(c, (int16_t)(r.x0 + 20), (int16_t)(r.y0 + 14), 10, 8u,
                             CGL_COLOR_AMBER, 200u);
        cgl_canvas_disc_soft(c, (int16_t)(r.x1 - 20), (int16_t)(r.y0 + 14), 10, 8u,
                             CGL_RGB565(60, 200, 255), 200u);
        break;
    }
}

static const cgl_widget_vt_t gallery__paint_vt = {
    .type = "gallery_paint",
    .draw = gallery__paint,
    .update = NULL,
    .event = NULL,
};

/* -------------------------------------------------------------------------- */
/* The list's rows (flash, not RAM: a row is a label pointer and a glyph)      */
/* -------------------------------------------------------------------------- */

static const cgl_list_item_t GALLERY_ROWS[APP_GALLERY_ROWS] = {
    { "Gradient ramp", &ICON_FRAME },
    { "Soft edges", NULL },
    { "Blur / frost", NULL },
    { "Radial disc", &ICON_CROSS },
    { "Slider + toggle", NULL },
    { "Icons", &ICON_ARROW },
};

/* -------------------------------------------------------------------------- */
/* Readouts and callbacks                                                     */
/* -------------------------------------------------------------------------- */

/** "ROW n/6" -- hand-built, because this project has no printf in its dependency
    set (`cgl_label_set_int` formats one integer and would need a second label). */
static void gallery__status(app_page_gallery_t *p)
{
    char t[12];
    uint16_t sel = cgl_list_selected(&p->list);
    uint8_t i = 0u;

    if (sel == CGL_LIST_NONE)
    {
        sel = 0u;
    }
    t[i++] = 'R';
    t[i++] = 'O';
    t[i++] = 'W';
    t[i++] = ' ';
    t[i++] = (char)('1' + (char)sel);
    t[i++] = '/';
    t[i++] = (char)('0' + (char)APP_GALLERY_ROWS);
    t[i] = '\0';
    cgl_label_set_text(&p->status, t);
}

/**
 * Publish the cursor: the card switches painter, the slider shows where in the list
 * we are, and the status line names it.
 *
 * Called **explicitly** after every cursor move rather than from `on_select`: that
 * callback means "the *user* picked a row" (a release, or `cgl_list_activate()`),
 * and moving a cursor is not picking. The page is the only thing that knows the
 * difference, so the page is what calls this.
 */
static void gallery__publish(app_page_gallery_t *p)
{
    uint16_t sel = cgl_list_selected(&p->list);

    if (sel == CGL_LIST_NONE)
    {
        return;
    }
    if (sel >= (uint16_t)APP_GALLERY_ROWS)
    {
        sel = (uint16_t)(APP_GALLERY_ROWS - 1u);
    }
    if (sel == p->shown)
    {
        return;
    }
    p->shown = sel;

    p->card.mode = (uint8_t)((sel < 4u) ? sel : 3u);
    cgl_widget_invalidate(&p->card.base);
    cgl_slider_set_percent(&p->slider,
                           (uint8_t)(((uint32_t)sel * 100u) / (uint32_t)(APP_GALLERY_ROWS - 1u)));
    gallery__status(p);
}

/** The button is focused, so the framework's key path presses it: this callback is
    the evidence that the click really happened, not merely that a pixel changed. */
static void gallery__on_click(cgl_button_t *b, void *user)
{
    app_page_gallery_t *p = (app_page_gallery_t *)user;

    (void)b;
    cgl_toggle_flip(&p->toggle);
}

/* -------------------------------------------------------------------------- */
/* Page                                                                       */
/* -------------------------------------------------------------------------- */

static void gallery__create(cgl_page_t *page)
{
    app_page_gallery_t *p = (app_page_gallery_t *)page;
    cgl_rect_t screen = cgl_rect(0, 0, (int16_t)(CGL_CFG_SCREEN_W - 1), (int16_t)(CGL_CFG_SCREEN_H - 1));
    cgl_rect_t list_box = cgl_rect_wh(GALLERY_X, GALLERY_Y, GALLERY_LIST_W, GALLERY_H);
    cgl_rect_t col_box = cgl_rect_wh(GALLERY_COL_X, GALLERY_Y, GALLERY_COL_W, GALLERY_H);
    cgl_widget_t *col[5];
    cgl_widget_t *icon_row[3];
    uint8_t i;

    cgl_panel_init(&p->root, "gal.root", screen, CGL_CFG_BG_COLOR, CGL_CFG_BG_COLOR);
    p->root.base.flags |= CGL_WF_CLIP;
    cgl_page_set_root(page, &p->root.base);

    cgl_panel_init(&p->top_bar, "gal.top_bar",
                  cgl_rect_wh(0, 0, CGL_CFG_SCREEN_W, PAGE_BAR_H), COL_BAR, COL_BAR);
    cgl_panel_init(&p->top_sep, "gal.top_sep",
                  cgl_rect_wh(0, PAGE_BAR_H, CGL_CFG_SCREEN_W, 1), COL_SEP, COL_SEP);
    cgl_label_init(&p->title, "gal.title", cgl_rect_wh(6, 0, 120, PAGE_BAR_H),
                  PAGE_FONT, "Gallery", CGL_CFG_FG_COLOR, COL_BAR, false);
    cgl_label_init(&p->status, "gal.status", cgl_rect_wh(150, 0, 164, PAGE_BAR_H),
                  PAGE_FONT, "ROW 1/6", CGL_COLOR_CREAM, COL_BAR, false);
    cgl_label_set_align(&p->status, CGL_ALIGN_RIGHT);

    /* --- left column: the list -------------------------------------------------
       The row height is derived from the font (`font->height + 4`), so "how many
       rows fit" is the list's own arithmetic and not a constant repeated here. */
    cgl_list_init(&p->list, "gal.list", list_box, PAGE_FONT,
                  CGL_RGB565(22, 26, 36), CGL_COLOR_CREAM,
                  CGL_CFG_ACCENT_COLOR, CGL_RGB565(20, 22, 30), COL_SEP);
    cgl_list_set_items(&p->list, GALLERY_ROWS, (uint16_t)APP_GALLERY_ROWS);
    cgl_list_set_icon_gap(&p->list, 6u);
    cgl_list_select(&p->list, 0u);
    /* Focus is *appearance only* on a list (it consumes no key -- see cgl_list.h),
       and this is what it buys: the focused cursor is drawn in the list's own
       `bg_sel`, whereas an unfocused one is a mix towards the row background. This
       list is the page's key-driven control, so it is the focused one. */
    cgl_list_set_focused(&p->list, true);

    /* --- right column: five slots, placed by the layout engine ---------------- */
    p->card.ramp.dir = (uint8_t)CGL_GRAD_V;
    (void)cgl_gradient_add_stop(&p->card.ramp, 0u, CGL_RGB565(20, 60, 140));
    (void)cgl_gradient_add_stop(&p->card.ramp, 96u, CGL_RGB565(60, 170, 190));
    (void)cgl_gradient_add_stop(&p->card.ramp, 176u, CGL_COLOR_AMBER);
    (void)cgl_gradient_add_stop(&p->card.ramp, 256u, CGL_RGB565(180, 40, 60));
    p->card.mode = 0u;
    cgl_widget_init(&p->card.base, &gallery__paint_vt, "gal.card",
                    cgl_rect_wh(GALLERY_COL_X, GALLERY_Y, GALLERY_COL_W, GALLERY_CARD_H));

    cgl_slider_init(&p->slider, "gal.slider",
                    cgl_rect_wh(GALLERY_COL_X, 0, GALLERY_COL_W, GALLERY_SLIDER_H),
                    CGL_RGB565(22, 26, 36), COL_TRACK, CGL_CFG_ACCENT_COLOR, CGL_COLOR_CREAM);
    cgl_slider_set_geometry(&p->slider, 3u, 9u, 1u);

    cgl_toggle_init(&p->toggle, "gal.toggle",
                    cgl_rect_wh(GALLERY_COL_X, 0, GALLERY_COL_W, GALLERY_TOGGLE_H),
                    CGL_RGB565(22, 26, 36), COL_TRACK, CGL_RGB565(60, 170, 190), CGL_COLOR_CREAM);

    cgl_button_init(&p->button, "gal.button",
                    cgl_rect_wh(GALLERY_COL_X, 0, GALLERY_COL_W, GALLERY_BUTTON_H),
                    "TAP: NEXT + FLIP", PAGE_FONT, COL_TRACK, CGL_CFG_ACCENT_COLOR, CGL_COLOR_CREAM);
    cgl_button_set_radius(&p->button, 6u, CGL_CFG_BG_COLOR);
    cgl_button_set_align(&p->button, CGL_ALIGN_CENTER);
    cgl_button_set_on_click(&p->button, gallery__on_click, p);
    /* * Hand the keys to the button, and to **nothing else** on this page.
     *
     *   The framework has no focus manager (`cgl_button.h`) -- the page says what has
     *   the keys -- and on this board exactly one thing can have them, because a tap
     *   is the only gesture there is. So the button gets them, its `on_click` flips
     *   the toggle, and the toggle itself is deliberately left unfocused: a focused
     *   toggle *also* consumes KEY_UP (it would flip on the framework's own path) and
     *   the two flips would cancel out -- a press that looks like it did nothing.
     *
     *   The label says what a tap does to the page as a whole ("NEXT": the cursor walks
     *   one row, see gallery__event; "FLIP": this button's callback fires). */
    cgl_button_set_focused(&p->button, true);

    for (i = 0u; i < 3u; i++)
    {
        cgl_icon_init(&p->icons[i], "gal.icon",
                      cgl_rect_wh(GALLERY_COL_X, 0, 30, GALLERY_ICONS_H),
                      CGL_COLOR_CREAM, COL_CARD_BG);
        cgl_icon_set_scale(&p->icons[i], 2u);
    }
    cgl_icon_set_mask(&p->icons[0], &ICON_FRAME);
    cgl_icon_set_mask(&p->icons[1], &ICON_ARROW);
    cgl_icon_set_mask(&p->icons[2], &ICON_CROSS);
    /* The third is the disabled-state reference: the same kind of glyph, faded
       towards its background by the framework's own mix. */
    cgl_icon_set_disabled(&p->icons[2], true);

    /* Four slots down the column, then a row of three inside the last one: the
       second call needs the first one's answer, which is exactly why it is a second
       call -- and that is the whole "layout engine" story in two lines. */
    col[0] = &p->card.base;
    col[1] = &p->slider.base;
    col[2] = &p->toggle.base;
    col[3] = &p->button.base;
    col[4] = &p->icons[0].base;
    cgl_layout_stack(col, 5u, col_box, CGL_LAYOUT_COL, 4, CGL_LAYOUT_START);

    icon_row[0] = &p->icons[0].base;
    icon_row[1] = &p->icons[1].base;
    icon_row[2] = &p->icons[2].base;
    cgl_layout_stack_equal(icon_row, 3u,
                           cgl_rect_wh(GALLERY_COL_X, p->icons[0].base.frame.y0, GALLERY_COL_W,
                                       GALLERY_ICONS_H),
                           CGL_LAYOUT_ROW, 8);

    /* The shadow follows the card: its frame is derived from the caster, and
       `cgl_shadow_init()` is what computes it (the reach is the caster moved by the
       offset, grown by spread + feather + 1 -- see cgl_shadow_extent()). */
    cgl_shadow_init(&p->card_shadow, "gal.shadow", p->card.base.frame,
                    3, 4, 2u, 7u, CGL_COLOR_BLACK, 150u);

    /* --- assembly: draw order is insertion order, so the shadow goes in first -- */
    cgl_widget_add_child(&p->root.base, &p->top_bar.base);
    cgl_widget_add_child(&p->root.base, &p->top_sep.base);
    cgl_widget_add_child(&p->root.base, &p->title.base);
    cgl_widget_add_child(&p->root.base, &p->status.base);
    cgl_widget_add_child(&p->root.base, &p->card_shadow.base);
    cgl_widget_add_child(&p->root.base, &p->card.base);
    cgl_widget_add_child(&p->root.base, &p->list.base);
    cgl_widget_add_child(&p->root.base, &p->slider.base);
    cgl_widget_add_child(&p->root.base, &p->toggle.base);
    cgl_widget_add_child(&p->root.base, &p->button.base);
    for (i = 0u; i < 3u; i++)
    {
        cgl_widget_add_child(&p->root.base, &p->icons[i].base);
    }

    p->shown = 0xFFFFu;
    gallery__publish(p);
}

static bool gallery__event(cgl_page_t *page, const cgl_event_t *ev)
{
    app_page_gallery_t *p = (app_page_gallery_t *)page;

    if (ev->kind != (uint8_t)CGL_EV_KEY_UP)
    {
        /* * Only the release does anything here, and everything else is deliberate:
         *
         *   KEY_DOWN   falls through to the focused button, whose press state (the
         *              label shifting by `press_shift`) is the visual half of the click
         *              completed below. The page must not eat it: a button that is
         *              given a release without a press does not fire.
         *   KEY_REPEAT is unreachable while this page is on top -- the port's long
         *              press at 600 ms posts BACK, the navigator pops the page on it,
         *              and the first repeat is only at 800 ms (see app_page_gallery.h).
         *              The handler that used to sit here scrolled the cursor on it and
         *              could never run: it is removed rather than left as decoration.
         *   KEY_LONG   is left alone on purpose, so the BACK that follows it reaches
         *              the navigator: "hold = back", the one rule every page here obeys.
         */
        return false;
    }

    if (ev->hold_ms >= BOARD_KEY_LONG_MS)
    {
        /* A release this late is not a tap. It cannot normally be seen at all (the
           page was popped at 600 ms), but a host test or another port can deliver it,
           and "a 700 ms press moved the cursor" is not a thing this page means. */
        return false;
    }

    /* Holding the key walks the cursor. Wrapping at the end keeps all six rows
       reachable with one key (the list itself clamps, which is right for a list but
       leaves the last rows unreachable on a single-key board). */
    if (cgl_list_selected(&p->list) >= (uint16_t)(APP_GALLERY_ROWS - 1u))
    {
        cgl_list_select(&p->list, 0u);
    }
    else
    {
        cgl_list_move(&p->list, 1);
    }
    gallery__publish(p);

    /* * Not consumed, and that is the whole design of this page in one line: the same
       release continues to the widget tree, where the focused button completes the
       press and fires `gallery__on_click()`, which flips the toggle. Consuming it here
       would make the page a "cursor only" screen and leave the button's own key path
       -- the thing this page exists to demonstrate -- unreachable. */
    return false;
}

static const cgl_page_vt_t gallery__vt = {
    .type = "page_gallery",
    .on_create = gallery__create,
    .on_destroy = NULL,
    .on_enter = NULL,
    .on_exit = NULL,
    .on_pause = NULL,
    .on_resume = NULL,
    .on_step = NULL, /* nothing simulates here: everything is drawn or tweened */
    .on_frame = NULL,
    .on_event = gallery__event,
};

void app_page_gallery_attach(cgl_page_t *page, const cgl_page_ctx_t *ctx)
{
    app_page_gallery_t *p = (app_page_gallery_t *)page;

    cgl_page_init(page, &gallery__vt, "gallery", (void *)ctx);
    p->screen = (ctx != NULL) ? ctx->screen : NULL;
    p->links = ((ctx != NULL) ? (app_links_t *)ctx->app : NULL);
}

#else /* !APP_FX_SHOWCASE */

/* This build has no gallery page. The translation unit still exists -- the firmware
   build collects its sources per directory -- so it compiles to the one symbol the
   page table refers to and nothing else. */
void app_page_gallery_attach(cgl_page_t *page, const cgl_page_ctx_t *ctx)
{
    (void)page;
    (void)ctx;
}

#endif /* APP_FX_SHOWCASE */
