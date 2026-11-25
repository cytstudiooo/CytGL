// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    app_page_image.c
  * @brief   Image page -- see app_page_image.h for what it is for.
  ******************************************************************************
  */
#include "app_page_image.h"

#include <cytgl/cgl_font.h>
#include <cytgl/cytgl_config.h>

#include "board_key.h" /* BOARD_KEY_LONG_MS: what "a tap" is (see image__event) */

#if APP_FX_IMAGE

/* The five baked assets. All of them come out of one 14 frame PNG set through
   tools/mkbmp.py, so the page is really "the same artwork, five ways of storing
   it" -- which is the only way the storage formats can be compared on a screen. */
#include "img_assets.h"    /* rgb565 80x80, img_still_a_img  */
#include "img_still_b.h"   /* rgb565 80x80, img_still_b_img  */
#include "img_anim.h"      /* cov8 560x40 strip, 14 x 40x40  */
#include "img_line.h"      /* mask1 40x40                   */
#include "img_pal.h"       /* pal8 40x40 + a 55 entry palette */

/* -------------------------------------------------------------------------- */
/* Layout                                                                     */
/* -------------------------------------------------------------------------- */

#define PAGE_FONT (&cgl_font_8x16)
#define PAGE_BAR_H 18

#define COL_BAR CGL_RGB565(24, 28, 40)
#define COL_SEP CGL_RGB565(96, 106, 132)
#define COL_CARD CGL_RGB565(30, 34, 46)
#define COL_FG CGL_CFG_FG_COLOR
#define COL_DIM CGL_CFG_ACCENT_COLOR

#define CARD_W 80
#define CARD_S 40 /* the small cards' side */

/* The two RGB565 stills, at their native 80x80 -- this is the one row of the page
   that shows what "bake at the displayed size" buys and what it costs. */
#define STILL_A_X 8
#define STILL_Y 24
#define STILL_B_X (STILL_A_X + CARD_W + 10)

/* The sprite and the three small cards share the 40 px grid. */
#define SMALL_Y 110
#define SMALL_A_X 8
#define SMALL_B_X (SMALL_A_X + CARD_S + 12)
#define SMALL_C_X (SMALL_B_X + CARD_S + 12)
#define SPR_X (SMALL_C_X + CARD_S + 12)

/* Where the sprite sits: the right of the big row, aligned with the stills. */
#define SPRITE_X (STILL_B_X + CARD_W + 12)
#define SPRITE_Y (STILL_Y + (CARD_W - CARD_S) / 2)

/**
 * The four tints, and their names.
 *
 * Names rather than numbers because the label line is the page's only readout and
 * "ink amber" is a claim a reader can check by looking at the picture above it,
 * while "ink 2" is not. The last entry is the framework's own "dimmed" mix, which
 * is the same 96 that cgl_button / cgl_toggle / cgl_icon use -- putting it in the
 * cycle is what makes "one table, four looks including the disabled one" visible.
 */
static const cgl_color_t s_tints[APP_IMAGE_TINTS] = {
    CGL_COLOR_AMBER,
    CGL_COLOR_CYAN,
    CGL_COLOR_MAGENTA,
    CGL_RGB565(255, 255, 255),
};
static const char *const s_tint_names[APP_IMAGE_TINTS] = {
    "amber", "cyan", "magenta", "white",
};

/** How long one animation frame dwells. 70 ms is about 14 fps, chosen so the
    astronaut is clearly stepping rather than flickering on a 60 Hz panel. */
#define SPRITE_FRAME_MS 70

/* -------------------------------------------------------------------------- */
/* Status line                                                                */
/* -------------------------------------------------------------------------- */

/**
 * Publish the frame index, the tint and the flash cost.
 *
 * The flash figure is **baked into the header by mkbmp.py** and copied here rather
 * than computed: `sizeof()` of the tables is not available to C (they are
 * `static const` in a header), and `bytes` is the only number the asset itself
 * carries. It is the number that decides whether the page is in this build at all
 * (see APP_FX_IMAGE in app_fx_config.h), so it belongs on the screen.
 */
/**
 * The flash the five assets cost, **read out of the descriptors**.
 *
 * Not a constant written beside them: a hard-coded "48.6K" on a screen is a number
 * that starts lying the first time somebody re-bakes an asset at a different size,
 * and nothing would say so. `cgl_img_t::bytes` is the asset's own size field, so
 * summing five of them is both the true figure and a second use of a field the host
 * test already asserts on. The `PAL8` palette is **not** in the sum -- `bytes` covers
 * the index table only -- which is why the line on screen says "tables" and not
 * "flash": the 110 B of palette is the difference between those two words.
 */
static uint32_t image__flash_bytes(void)
{
    return (uint32_t)img_still_a_img.bytes + (uint32_t)img_still_b_img.bytes +
           (uint32_t)img_anim_img.bytes + (uint32_t)img_line_img.bytes +
           (uint32_t)img_pal_img.bytes;
}

/**
 * Append to a bounded buffer. The framework has no snprintf (see README, "no printf")
 * and `CGL_CFG_LABEL_MAX_TEXT` is 32 bytes, so every readout in this application is
 * spelled out -- but spelled out **once, here**, rather than as a wall of
 * `buf[k++] = 'x'` lines that nobody can read back.
 *
 * Every byte the status line writes goes through this, the single-character form
 * included. The first version of it wrote the digits directly and let the compiler
 * notice (`-Wstringop-overflow`, "writing 1 byte into a region of size 0"), which is
 * the right way to find out: the whole line was 34 bytes long against a 32 byte
 * buffer, and the direct writes were the only reason it was *ever* 34.
 */
static void image__put(char *buf, uint16_t *k, const char *s)
{
    while ((*s != '\0') && (*k < (uint16_t)(CGL_CFG_LABEL_MAX_TEXT - 1u)))
    {
        buf[(*k)++] = *s++;
    }
    buf[*k] = '\0';
}

static void image__putc(char *buf, uint16_t *k, char c)
{
    if (*k < (uint16_t)(CGL_CFG_LABEL_MAX_TEXT - 1u))
    {
        buf[(*k)++] = c;
    }
    buf[*k] = '\0';
}

static void image__status(app_page_image_t *p)
{
    char buf[CGL_CFG_LABEL_MAX_TEXT];
    const uint16_t frame = cgl_sprite_get_frame(&p->sprite);
    const uint32_t bytes = image__flash_bytes();
    uint16_t k = 0u;

    /* "frame 07/14  magenta  46.8K". The longest tint name is the binding case:
       6 + 2 + 5 + 7 + 6 = **26** of the 32 bytes available, so the line cannot
       overflow however long a tint name gets -- and `image__put` would cut it rather
       than write past the end either way. */
    buf[0] = '\0';
    image__put(buf, &k, "frame ");
    image__putc(buf, &k, (char)('0' + (frame / 10u)));
    image__putc(buf, &k, (char)('0' + (frame % 10u)));
    image__put(buf, &k, "/14  ");
    image__put(buf, &k, s_tint_names[p->tint]);
    image__put(buf, &k, "  ");
    image__putc(buf, &k, (char)('0' + ((bytes / 1024u) / 10u)));
    image__putc(buf, &k, (char)('0' + ((bytes / 1024u) % 10u)));
    image__putc(buf, &k, '.');
    image__putc(buf, &k, (char)('0' + (((bytes % 1024u) * 10u) / 1024u)));
    image__put(buf, &k, "K");

    cgl_label_set_text(&p->status, buf);
}

/* -------------------------------------------------------------------------- */
/* Tint cycling                                                               */
/* -------------------------------------------------------------------------- */

/**
 * Move to the next tint and repaint the two pictures that use one.
 *
 * Only the `COV8` widgets take the tint: `RGB565` and `PAL8` carry their own colours
 * and the framework says so in the header ("`ink` is ignored by RGB565 and PAL8").
 * Calling the setter on them anyway would be a no-op that looks like it worked,
 * which is exactly what this page is meant to make visible -- so it does not do
 * that, and the two stills stay put as the control.
 */
static void image__next_tint(app_page_image_t *p)
{
    p->tint = (uint8_t)((p->tint + 1u) % APP_IMAGE_TINTS);

    cgl_image_set_colors(&p->tinted, s_tints[p->tint], COL_CARD);
    cgl_image_set_colors(&p->line, s_tints[p->tint], COL_CARD);
    cgl_sprite_set_colors(&p->sprite, s_tints[p->tint], COL_CARD);

    image__status(p);
}

/* -------------------------------------------------------------------------- */
/* Page lifecycle                                                             */
/* -------------------------------------------------------------------------- */

static void image__create(cgl_page_t *page)
{
    app_page_image_t *p = (app_page_image_t *)page;

    /* --- chrome --------------------------------------------------------- */
    /* `cgl_panel_t` takes a border colour as well as a background; `CGL_COLOR_BLACK`
       with a zero width is the framework's "no border" spelling and is what every
       other page in this application passes (see app_page_gallery.c). */
    cgl_panel_init(&p->root, "root",
                   cgl_rect_wh(0, 0, CGL_CFG_SCREEN_W, CGL_CFG_SCREEN_H),
                   CGL_CFG_BG_COLOR, CGL_COLOR_BLACK);
    cgl_panel_init(&p->top_bar, "bar",
                   cgl_rect_wh(0, 0, CGL_CFG_SCREEN_W, PAGE_BAR_H),
                   COL_BAR, CGL_COLOR_BLACK);
    cgl_panel_init(&p->top_sep, "sep",
                   cgl_rect_wh(0, PAGE_BAR_H - 1, CGL_CFG_SCREEN_W, 1),
                   COL_SEP, CGL_COLOR_BLACK);

    /*
     * Install the tree root **first**, before any child is added.
     *
     * `cgl_page_set_root()` is what tells the navigator which widget to paint; a page
     * that builds a perfectly good tree and forgets this one call comes up **blank**,
     * because `page->root` stays NULL and there is nothing for the walker to draw.
     * Every other page in this application does it here, and the omission is invisible
     * to a host test that draws `page->root.base` by hand -- which is precisely what
     * the first version of tests/image_page_test.c did, and why it passed while the
     * page showed nothing on the board. The test now asserts this field (see
     * `cgl_page_root()` in section 1).
     */
    cgl_page_set_root(page, &p->root.base);

    /* The bar is 320 px and `cgl_font_8x16` is 8 px per character, so 30 characters
       fit with 80 px to spare. A label that overruns its frame does not wrap -- it
       runs straight into whatever is next to it, which is exactly what the first
       version of this bar did (a 28 character title and "tap = tint" on top of its
       last six). So the title is kept to 16 characters and the hint starts at 232. */
    cgl_label_init(&p->title, "title", cgl_rect_wh(6, 1, 224, PAGE_BAR_H - 2),
                   PAGE_FONT, "IMAGE  cgl_image", COL_FG, COL_BAR, true);
    cgl_label_init(&p->hint, "hint", cgl_rect_wh(232, 1, 82, PAGE_BAR_H - 2),
                   PAGE_FONT, "tap = tint", COL_DIM, COL_BAR, true);

    cgl_label_init(&p->status, "status", cgl_rect_wh(6, CGL_CFG_SCREEN_H - 16, 308, 14),
                   PAGE_FONT, "", COL_DIM, CGL_CFG_BG_COLOR, true);

    /* --- the two RGB565 stills -------------------------------------------
       Frame == picture, exactly, so the reader sees the raw asset with nothing
       between them and the panel. No scale (there is none to apply) and no tint
       (RGB565 carries its own colour, and pretending otherwise would be the lie
       this page exists to avoid). */
    cgl_image_init(&p->still_a, "stillA", cgl_rect_wh(STILL_A_X, STILL_Y, CARD_W, CARD_W),
                   CGL_COLOR_WHITE, COL_CARD);
    cgl_image_set_img(&p->still_a, &img_still_a_img);
    cgl_image_fit(&p->still_a);

    cgl_image_init(&p->still_b, "stillB", cgl_rect_wh(STILL_B_X, STILL_Y, CARD_W, CARD_W),
                   CGL_COLOR_WHITE, COL_CARD);
    cgl_image_set_img(&p->still_b, &img_still_b_img);
    cgl_image_fit(&p->still_b);

    /* --- the 14 frame strip ----------------------------------------------
       One asset, one pointer, one uint16 index. The cell size is the only thing
       the caller states; the frame count is derived from it, which is why it
       cannot disagree with the picture (see cgl_sprite.h). */
    cgl_sprite_init(&p->sprite, "sprite",
                    cgl_rect_wh(SPRITE_X, SPRITE_Y, CARD_S, CARD_S),
                    s_tints[0], COL_CARD);
    cgl_sprite_set_sheet(&p->sprite, &img_anim_img, 40u, 40u);
    cgl_sprite_set_frame_ms(&p->sprite, SPRITE_FRAME_MS);
    cgl_sprite_set_pingpong(&p->sprite, false);

    /* --- the three small cards -------------------------------------------
       Same 40x40 source, three storage formats, so the sizes below are a fair
       comparison and the pictures are directly comparable:
           COV8   1600 B   8 bits of coverage, tintable, antialiased
           MASK1   200 B   1 bit, tintable, hard edged  (8x smaller than COV8)
           PAL8   1600 B  + a 55 entry palette, its own colours, not tintable     */
    /* The still's asset is a **view onto cell 0 of the strip**, not a second bake.
       That is the point of the row it sits in: one table, two uses, and the
       framework code that makes it possible is `cgl_img_sub()` -- 32 bytes of
       descriptor and no copied pixels. */
    (void)cgl_img_sub(&img_anim_img, cgl_rect_wh(0, 0, CARD_S, CARD_S), &p->cell0);

    cgl_image_init(&p->tinted, "cov8", cgl_rect_wh(SMALL_A_X, SMALL_Y, CARD_S, CARD_S),
                   s_tints[0], COL_CARD);
    cgl_image_set_img(&p->tinted, &p->cell0);
    cgl_image_fit(&p->tinted);

    cgl_image_init(&p->line, "mask1", cgl_rect_wh(SMALL_B_X, SMALL_Y, CARD_S, CARD_S),
                   s_tints[0], COL_CARD);
    cgl_image_set_img(&p->line, &img_line_img);

    cgl_image_init(&p->palett, "pal8", cgl_rect_wh(SMALL_C_X, SMALL_Y, CARD_S, CARD_S),
                   s_tints[0], COL_CARD);
    cgl_image_set_img(&p->palett, &img_pal_img);

    /* --- attach, in draw order --------------------------------------------
       `cgl_widget_add_child()` returns false and **counts** a rejection
       (cgl_widget_children_dropped()), so a page that silently lost a card is a
       countable event rather than a mystery. The cap is CGL_CFG_WIDGET_MAX_CHILDREN
       per parent and this page adds 11 to one root. */
    (void)cgl_widget_add_child(&p->root.base, &p->top_bar.base);
    (void)cgl_widget_add_child(&p->root.base, &p->top_sep.base);
    (void)cgl_widget_add_child(&p->root.base, &p->title.base);
    (void)cgl_widget_add_child(&p->root.base, &p->hint.base);
    (void)cgl_widget_add_child(&p->root.base, &p->still_a.base);
    (void)cgl_widget_add_child(&p->root.base, &p->still_b.base);
    (void)cgl_widget_add_child(&p->root.base, &p->sprite.base);
    (void)cgl_widget_add_child(&p->root.base, &p->tinted.base);
    (void)cgl_widget_add_child(&p->root.base, &p->line.base);
    (void)cgl_widget_add_child(&p->root.base, &p->palett.base);
    (void)cgl_widget_add_child(&p->root.base, &p->status.base);

    p->tint = 0u;
    p->tint_b = 0xFFu; /* force the first publish */
    image__status(p);
    p->tint_b = (uint8_t)cgl_sprite_get_frame(&p->sprite);

    /* Started **after** the tree exists, so the first band is already the sprite's
       first frame rather than a cleared rectangle. */
    cgl_sprite_set_playing(&p->sprite, true);
}

static void image__step(cgl_page_t *page, uint32_t dt_ms)
{
    app_page_image_t *p = (app_page_image_t *)page;

    /* The sprite advances itself through the widget tree, so it needs nothing from
       here. What does need it is the status line's frame readout: at 14 fps the
       label is rewritten on every frame in which the index changed and **not** on
       the frames in which it did not, which is the difference between a page that
       reports damage every 16 ms and one that reports it every 70 ms.

       Comparing against the last published value (rather than always writing) is
       also why `cgl_label_set_text()` does not need a "did it change" check of its
       own: two independent guards on the same property would be one too many. */
    (void)dt_ms;
    if (cgl_sprite_get_frame(&p->sprite) != p->tint_b)
    {
        p->tint_b = cgl_sprite_get_frame(&p->sprite);
        image__status(p);
    }
}

static bool image__event(cgl_page_t *page, const cgl_event_t *ev)
{
    app_page_image_t *p = (app_page_image_t *)page;

    if ((ev->kind == CGL_EV_KEY_UP) && (ev->hold_ms < BOARD_KEY_LONG_MS))
    {
        image__next_tint(p);
        /* Not consumed: the same tap then reaches the framework's own key path,
           which is the rule app_page_gallery.c documents for the same reason. */
        return false;
    }
    return false;
}

static const cgl_page_vt_t image__vt = {
    .type = "page_image",
    .on_create = image__create,
    .on_destroy = NULL,
    .on_enter = NULL,
    .on_exit = NULL,
    .on_pause = NULL,
    .on_resume = NULL,
    .on_step = image__step,
    .on_frame = NULL,
    .on_event = image__event,
};

void app_page_image_attach(cgl_page_t *page, const cgl_page_ctx_t *ctx)
{
    app_page_image_t *p = (app_page_image_t *)page;

    cgl_page_init(page, &image__vt, "image", (void *)ctx);
    p->screen = (ctx != NULL) ? ctx->screen : NULL;
    p->links = ((ctx != NULL) ? (app_links_t *)ctx->app : NULL);
}

#else /* !APP_FX_IMAGE */

/* This build has no image page -- its 49 800 B of baked assets do not fit beside
   the G431 demo's text in 128 KB of flash (see app_fx_config.h). The translation
   unit still exists, because the firmware build collects its sources per directory,
   so it compiles to the one symbol the page table refers to and nothing else. */
void app_page_image_attach(cgl_page_t *page, const cgl_page_ctx_t *ctx)
{
    (void)page;
    (void)ctx;
}

#endif /* APP_FX_IMAGE */