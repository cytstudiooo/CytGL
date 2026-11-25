// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    app_page_image.h
  * @brief   Image page: the four storage formats, integer scaling, tinting, a
  *          sub-rectangle view and a 14 frame sprite -- on one screen.
  *
  *  What it is for
  *  --------------
  *  The same job the gallery page does for a round of widgets: an image module
  *  whose every claim is numerical (a stride, a bit order, a coverage byte, a
  *  frame index) produces pictures that are all "obviously fine" and none of them
  *  tell you which. This page puts one asset in **all four formats** side by side,
  *  at **three scales**, in **three tints**, plus a live animation -- so the claims
  *  have a picture to go with them.
  *
  *  It is gated behind `APP_FX_IMAGE` (see app_fx_config.h), and the reason is
  *  **flash**, not RAM: the five baked assets come to 49 800 B, which does not fit
  *  beside the G431 demo's 75 180 B of text in 128 KB. The H563 demo builds it. The
  *  page prints that figure in its status line, computed from the assets themselves.
  *
  *  It is reached from the **showcase submenu**, not from the main menu -- see the
  *  warning on `APP_SHOWCASE_ROWS` in app_page_showcase.h: the main menu's rows are
  *  laid out at a hand-computed pitch that is already at its limit at six rows.
  *
  *  One key, and what it actually does here
  *  ----------------------------------------
  *  These boards have one key and no touch panel, and a pushed page never sees a
  *  `KEY_REPEAT` (the port spends it on the long-press `CGL_EV_BACK` that leaves the
  *  page -- see the note in app_page_gallery.h, which measured it). So the key is
  *  spent on the one thing a picture page can show that a static one cannot:
  *
  *      tap  ->  cycle the **ink colour** of the tintable pictures
  *
  *  That is the page's whole argument in one control. A `COV8` asset is eight bits
  *  per pixel of **coverage** and no colour at all, so the same 1600-byte table
  *  serves the amber sprite, the cyan one and the dimmed one in a disabled row.
  *  Pressing the key walks the tint and the label names it, which is a claim you
  *  can read off the screen rather than one you have to take on trust.
  *
  *  Layout
  *  ------
  *      +--------------------------------------------------+
  *      | IMAGE  cgl_image / cgl_sprite          tap = tint |  bar, 18 px
  *      +--------------------------------------------------+
  *      | [ rgb565 80x80 ]  [ rgb565 80x80 ]  [ 14 frames ] |
  *      |   still A          still B          cov8 40x40    |  y 22..102
  *      +--------------------------------------------------+
  *      | [ cov8 40x40 ]  [ mask1 40x40 ]  [ pal8 40x40 ]   |
  *      |   tinted          hard edge       55 colours      |  y 106..146
  *      +--------------------------------------------------+
  *      | frame 07/14   ink amber   48.6 KiB of tables           |  status, 16 px
  *      +--------------------------------------------------+
  ******************************************************************************
  */
#ifndef APP_PAGE_IMAGE_H
#define APP_PAGE_IMAGE_H

#include <cytgl/cgl_types.h>
#include <cytgl/cgl_page.h>
#include <cytgl/cgl_panel.h>
#include <cytgl/cgl_label.h>
#include <cytgl/cgl_image.h>
#include <cytgl/cgl_screen.h>

#include "app_ctx.h"
#include "app_fx_config.h"

/**
 * The tint cycle. Four entries because four is what a reader can hold in their head
 * while watching: "the same table, four colours" is the claim, and eight would make
 * the cycle too long to watch all the way round.
 */
#define APP_IMAGE_TINTS 4

typedef struct app_page_image
{
    cgl_page_t base; /**< <- must be the first member */

    cgl_screen_t *screen;
    app_links_t *links;

    cgl_panel_t root;
    cgl_panel_t top_bar;
    cgl_panel_t top_sep;

    cgl_label_t title;
    cgl_label_t status; /**< frame index, current ink, and the asset's flash cost */
    cgl_label_t hint;

    /* The two RGB565 stills: raw pictures, colour and all, no tint and no scale. */
    cgl_image_t still_a;
    cgl_image_t still_b;

    /* The 14 frame strip, and one `COV8` still next to it so the two uses of the
       same format can be compared side by side.

       `cell0` is the still's asset: a `cgl_img_t` **view** onto the first cell of
       the strip, built once in on_create by `cgl_img_sub()`. It is kept here rather
       than baked as its own asset precisely so the page shows the view API doing
       what it is for -- one 22 400 byte table serving both a still and a
       fourteen frame animation, with zero pixels copied and 32 bytes of RAM for
       the descriptor. It is a member (not a local) only because the widget stores
       a pointer to it. */
    cgl_img_t cell0;
    cgl_sprite_t sprite;
    cgl_image_t tinted;

    /* The other two formats, at the same 40x40 size, so the picture on the screen
       is the comparison: 200 bytes of `MASK1` against 1600 of `PAL8` against 1600
       of `COV8` against 12800 of `RGB565`. */
    cgl_image_t line;   /**< MASK1: hard edged, 1 bit per pixel  */
    cgl_image_t palett; /**< PAL8: 55 real colours, 1 byte per pixel */

    uint8_t tint;   /**< index into `s_tints`                */
    uint8_t tint_b; /**< last published tint, so the label is only rewritten on change */
} app_page_image_t;

/** Create the page (registration only; see `cgl_page_ctx_t` and app_ctx.h). */
void app_page_image_attach(cgl_page_t *page, const cgl_page_ctx_t *ctx);

#endif /* APP_PAGE_IMAGE_H */