// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_icon.c
  * @brief   LCD UI framework - tintable 1-bit icon.
  ******************************************************************************
  */
#include <cytgl/cgl_icon.h>

/* How far the disabled glyph fades towards the background, out of 256. The same
   number cgl_button.c and cgl_toggle.c use for their disabled look -- one
   definition of "dimmed" in the framework rather than three, so a disabled icon
   next to a disabled button does not read as a different kind of off. */
#define ICON__DISABLED_MIX 96u

static uint32_t s_icon_rejected;

uint32_t cgl_icon_rejected(void)
{
    return s_icon_rejected;
}

void cgl_icon_draw_mask(cgl_canvas_t *c, const cgl_icon_mask_t *mask, int16_t x, int16_t y,
                        uint8_t scale, cgl_color_t color)
{
    uint8_t bpr;
    uint16_t row;

    if ((mask == NULL) || (mask->data == NULL) || (scale == 0u) ||
        (mask->width == 0u) || (mask->height == 0u))
    {
        return;
    }
    bpr = (uint8_t)((mask->width + 7u) / 8u); /* bytes per row */

    for (row = 0u; row < mask->height; row++)
    {
        const uint8_t *line = &mask->data[(uint32_t)row * (uint32_t)bpr];
        uint16_t col;

        for (col = 0u; col < mask->width; col++)
        {
            const int16_t px = (int16_t)(x + (int16_t)(col * scale));
            const int16_t py = (int16_t)(y + (int16_t)(row * scale));

            /* bit 0 of each byte is the left-most pixel -- the font's convention
               (cgl_font.h), kept identical so one baker serves both. */
            if ((line[col >> 3] & (uint8_t)(1u << (col & 7u))) == 0u)
            {
                continue;
            }
            cgl_canvas_fill_rect(c, cgl_rect_wh(px, py, (int16_t)scale, (int16_t)scale), color);
        }
    }
}

int16_t cgl_icon_mask_h(const cgl_icon_mask_t *mask, uint8_t scale)
{
    if ((mask == NULL) || (scale == 0u))
    {
        return 0;
    }
    return (int16_t)((int16_t)mask->height * (int16_t)scale);
}

int16_t cgl_icon_mask_w(const cgl_icon_mask_t *mask, uint8_t scale)
{
    if ((mask == NULL) || (scale == 0u))
    {
        return 0;
    }
    return (int16_t)((int16_t)mask->width * (int16_t)scale);
}

/* -------------------------------------------------------------------------- */
/* draw                                                                       */
/* -------------------------------------------------------------------------- */

/** The colour the glyph is actually painted with, after `disabled`. */
static cgl_color_t icon__ink(const cgl_icon_t *ic)
{
    if (ic->disabled != 0u)
    {
        return cgl_color_lerp_q8(ic->fg, ic->bg, ICON__DISABLED_MIX);
    }
    return ic->fg;
}

/** The glyph's top-left corner inside the frame, or in the frame's own coordinates
    when there is no room to place it (so the draw is still inside the frame). */
static void icon__origin(const cgl_icon_t *ic, int16_t *ox, int16_t *oy)
{
    const int16_t gw = cgl_icon_mask_w(ic->mask, ic->scale);
    const int16_t gh = cgl_icon_mask_h(ic->mask, ic->scale);
    const int16_t fw = cgl_rect_width(ic->base.frame);
    int16_t x = ic->base.frame.x0;

    switch (ic->align)
    {
    case CGL_ALIGN_CENTER:
        x = (int16_t)(ic->base.frame.x0 + ((fw - gw) / 2));
        break;
    case CGL_ALIGN_RIGHT:
        x = (int16_t)(ic->base.frame.x1 - gw + 1);
        break;
    default: /* CGL_ALIGN_LEFT */
        break;
    }
    /* A glyph wider than its frame is clamped to the left edge rather than centred
       to a negative x: half of a too-wide glyph is at least a recognisable shape,
       and the clip the walker installs turns the rest into "drawn, then cut",
       which is the honest failure. */
    if (x < ic->base.frame.x0)
    {
        x = ic->base.frame.x0;
    }
    *ox = x;
    *oy = (int16_t)(ic->base.frame.y0 + ((cgl_rect_height(ic->base.frame) - gh) / 2));
    if (*oy < ic->base.frame.y0)
    {
        *oy = ic->base.frame.y0;
    }
}

static void icon__draw(cgl_widget_t *w, cgl_canvas_t *c)
{
    cgl_icon_t *ic = (cgl_icon_t *)w;
    int16_t ox;
    int16_t oy;

    /* Self-clearing: the frame is this widget's bounding box and the framework
       gives it no background to show through (see the CytGL manual, section 16.1). */
    cgl_canvas_fill_rect(c, w->frame, ic->bg);

    if (ic->mask == NULL)
    {
        return; /* an icon with no asset is a background, not an error */
    }
    icon__origin(ic, &ox, &oy);
    cgl_icon_draw_mask(c, ic->mask, ox, oy, ic->scale, icon__ink(ic));
}

static const cgl_widget_vt_t icon__vt = {
    /* Designated initialisers, never positional: cgl_widget_vt_t grows members as
       the framework evolves and positional initialisation silently shifts. */
    .type = "icon",
    .draw = icon__draw,
    .update = NULL,
    /* .event stays NULL: an icon is decoration. It has no state to toggle and
       nothing to actuate, so consuming an event would only take it away from the
       widget that can do something with it -- the rule cgl_toggle documents for
       KEY_DOWN. An icon that should *do* something is a cgl_button with an icon
       drawn on it by its page. */
    .event = NULL,
};

/* -------------------------------------------------------------------------- */
/* API                                                                        */
/* -------------------------------------------------------------------------- */

void cgl_icon_init(cgl_icon_t *ic, const char *name, cgl_rect_t frame,
                   cgl_color_t fg, cgl_color_t bg)
{
    cgl_widget_init(&ic->base, &icon__vt, name, frame);
    ic->mask = NULL;
    ic->fg = fg;
    ic->bg = bg;
    ic->scale = 1u;
    ic->align = (uint8_t)CGL_ALIGN_CENTER;
    ic->disabled = 0u;
}

void cgl_icon_set_mask(cgl_icon_t *ic, const cgl_icon_mask_t *mask)
{
    if (ic->mask != mask)
    {
        ic->mask = mask;
        cgl_widget_invalidate(&ic->base);
    }
}

void cgl_icon_set_colors(cgl_icon_t *ic, cgl_color_t fg, cgl_color_t bg)
{
    if ((ic->fg != fg) || (ic->bg != bg))
    {
        ic->fg = fg;
        ic->bg = bg;
        cgl_widget_invalidate(&ic->base);
    }
}

void cgl_icon_set_scale(cgl_icon_t *ic, uint8_t scale)
{
    if ((scale == 0u) || (scale > (uint8_t)CGL_CFG_ICON_MAX_SCALE))
    {
        s_icon_rejected++;
        return;
    }
    if (ic->scale != scale)
    {
        ic->scale = scale;
        cgl_widget_invalidate(&ic->base);
    }
}

uint8_t cgl_icon_get_scale(const cgl_icon_t *ic)
{
    return ic->scale;
}

void cgl_icon_set_align(cgl_icon_t *ic, cgl_align_t align)
{
    const uint8_t a = (uint8_t)align;

    if (ic->align != a)
    {
        ic->align = a;
        cgl_widget_invalidate(&ic->base);
    }
}

void cgl_icon_set_disabled(cgl_icon_t *ic, bool disabled)
{
    const uint8_t d = disabled ? 1u : 0u;

    if (ic->disabled != d)
    {
        ic->disabled = d;
        cgl_widget_invalidate(&ic->base);
    }
}

bool cgl_icon_is_disabled(const cgl_icon_t *ic)
{
    return ic->disabled != 0u;
}
