// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_button.c
  * @brief   LCD UI framework - push button widget.
  *
  *  See cgl_button.h for the state model and for who decides what input the
  *  button takes. Three implementation notes are worth having here.
  *
  *  Painting order, and why the corners are cut last
  *  ------------------------------------------------
  *      1  frame filled with `corner`          (only when radius > 1)
  *      2  outer silhouette in `border`        (only when border_w > 0)
  *      3  inner silhouette in the fill        (always)
  *      4  corners of the **outer** silhouette re-filled with `corner`
  *
  *  Step 1 is what keeps the widget self-clearing: a rounded rectangle does not
  *  cover its frame and the framework paints no background for a widget. Step 4
  *  then removes what steps 2 and 3 put outside the silhouette -- it is last
  *  because it is the only one that knows the final shape, and it uses the
  *  *outer* radius because that is the outline the eye sees.
  *
  *  The inner silhouette deliberately does **not** cut its own corners: what is
  *  outside it but inside the outer one is the ring, which is exactly what step
  *  2 already put there.
  *
  *  A gradient does not know about corners
  *  --------------------------------------
  *  `cgl_canvas_fill_rect_gradient_stops()` fills a rectangle, so a rounded
  *  button with a ramp paints the ramp over the whole inner rectangle and lets
  *  step 4 cut the corners afterwards. That is one extra pass over at most
  *  `2 * radius` rows, and it keeps the corner arithmetic in one place instead
  *  of duplicating a ramp walk with an inset.
  *
  *  border_w is clamped at draw time, not at set time
  *  --------------------------------------------------
  *  `cgl_widget_set_frame()` is public and a page may resize a button after
  *  configuring it, so the clamp ("always leave one pixel line of button
  *  between the two sides of the ring") is applied every draw. The setter
  *  stores what the caller asked for and compares that, which is also what
  *  makes "repaint only when it really changed" honest.
  ******************************************************************************
  */
#include <cytgl/cgl_button.h>

/* cgl_math_isqrt() -- the integer square root the corner profile is built from.
   It arrives through cgl_button.h -> cgl_widget.h -> cgl_canvas.h -> cgl_math.h,
   but this file names it directly, so it says so directly (same rule as
   cgl_bar.c). */
#include <cytgl/cgl_math.h>

/* -------------------------------------------------------------------------- */
/* counters                                                                   */
/* -------------------------------------------------------------------------- */

static uint32_t s_clicks = 0u;

uint32_t cgl_button_clicks(void)
{
    return s_clicks;
}

/* -------------------------------------------------------------------------- */
/* rounded-rectangle geometry                                                 */
/* -------------------------------------------------------------------------- */

/**
 * How many pixels to leave off each end of row `y` so that the silhouette is a
 * rounded rectangle of `radius`.
 *
 * The corner is a quarter circle of radius `R = radius - 1` centred one pixel
 * inside the frame, so the outline is tangent to both edges: the edge row loses
 * `R` pixels on each side and the row `R` pixels in loses none. `R - 1` would
 * put the circle's origin *on* the edge and cut a full radius off the first
 * row, which is visibly more than a "rounded corner".
 *
 * The profile is computed with `cgl_math_isqrt()` **once per row**, not once
 * per pixel -- a button is a handful of pixels tall, so that is a handful of
 * square roots per band.
 */
static int16_t button__inset(uint8_t radius, int16_t y, int16_t y0, int16_t y1)
{
    int32_t R;
    int32_t d;
    int32_t k;

    if (radius <= 1u)
    {
        return 0;
    }
    R = (int32_t)radius - 1;
    d = (int32_t)y - (int32_t)y0;
    {
        int32_t d1 = (int32_t)y1 - (int32_t)y;
        if (d1 < d)
        {
            d = d1;
        }
    }
    if (d >= R)
    {
        return 0; /* the straight part of the edge */
    }
    k = R - d; /* 1..R: distance from the corner centre */
    return (int16_t)(R - (int32_t)cgl_math_isqrt((uint32_t)((R * R) - (k * k))));
}

/** One rounded silhouette (no corner painting -- see the file comment). */
static void button__shape(cgl_canvas_t *c, cgl_rect_t r, uint8_t radius,
                          const cgl_gradient_t *g, cgl_color_t flat)
{
    int16_t y;

    if (cgl_rect_is_empty(r))
    {
        return;
    }
    if ((g != NULL) && (g->count >= 2u))
    {
        cgl_canvas_fill_rect_gradient_stops(c, r, g);
        return;
    }
    if (radius <= 1u)
    {
        cgl_canvas_fill_rect(c, r, flat);
        return;
    }
    for (y = r.y0; y <= r.y1; y++)
    {
        int16_t ins = button__inset(radius, y, r.y0, r.y1);

        if ((int16_t)(r.x0 + ins) > (int16_t)(r.x1 - ins))
        {
            continue; /* the row is entirely outside the silhouette */
        }
        cgl_canvas_hline(c, (int16_t)(r.x0 + ins), (int16_t)(r.x1 - ins), y, flat);
    }
}

/** Re-fill the four corner areas with `corner` (step 4 of the file comment). */
static void button__cut_corners(cgl_canvas_t *c, cgl_rect_t r, uint8_t radius,
                                cgl_color_t corner)
{
    int16_t y;

    for (y = r.y0; y <= r.y1; y++)
    {
        int16_t ins = button__inset(radius, y, r.y0, r.y1);

        if (ins <= 0)
        {
            continue;
        }
        cgl_canvas_hline(c, r.x0, (int16_t)(r.x0 + ins - 1), y, corner);
        cgl_canvas_hline(c, (int16_t)(r.x1 - ins + 1), r.x1, y, corner);
    }
}

/** `frame` inset by `bw` on every side (the caption box and the fill box). */
static cgl_rect_t button__inner(cgl_rect_t frame, uint8_t bw)
{
    return cgl_rect((int16_t)(frame.x0 + bw), (int16_t)(frame.y0 + bw),
                    (int16_t)(frame.x1 - bw), (int16_t)(frame.y1 - bw));
}

/**
 * The ring thickness that actually fits: at most half of the shorter side
 * rounded down, so that at least one pixel line of button survives between the
 * two sides of the ring.
 */
static uint8_t button__border_fit(cgl_rect_t frame, uint8_t wanted)
{
    int16_t short_side = cgl_rect_width(frame);

    if (cgl_rect_height(frame) < short_side)
    {
        short_side = cgl_rect_height(frame);
    }
    if (short_side < 3)
    {
        return 0u;
    }
    {
        uint8_t max_w = (uint8_t)((short_side - 1) / 2);
        return (wanted > max_w) ? max_w : wanted;
    }
}

/* -------------------------------------------------------------------------- */
/* draw                                                                       */
/* -------------------------------------------------------------------------- */

static void button__draw_caption(const cgl_button_t *b, cgl_canvas_t *c,
                                 cgl_rect_t box, cgl_color_t fg)
{
    int16_t tw = cgl_font_text_width(b->font, b->text);
    int16_t bw = (int16_t)cgl_rect_width(box);
    int16_t x = box.x0;
    int16_t y = (int16_t)(box.y0 + ((cgl_rect_height(box) - (int16_t)b->font->height) / 2));
    int16_t shift = ((b->pressed != 0u) && (b->disabled == 0u)) ? (int16_t)b->press_shift : 0;

    if (y < box.y0)
    {
        y = box.y0;
    }
    switch ((cgl_align_t)b->align)
    {
    case CGL_ALIGN_CENTER:
        x = (int16_t)(box.x0 + ((bw - tw) / 2));
        break;
    case CGL_ALIGN_RIGHT:
        x = (int16_t)(box.x1 - tw + 1);
        break;
    case CGL_ALIGN_LEFT:
    default:
        break;
    }
    if (x < box.x0)
    {
        x = box.x0;
    }
    cgl_font_draw_text(c, b->font, (int16_t)(x + shift), (int16_t)(y + shift), b->text, fg);
}

static void button__draw(cgl_widget_t *w, cgl_canvas_t *c)
{
    cgl_button_t *b = (cgl_button_t *)w;
    cgl_rect_t frame = w->frame;
    cgl_rect_t inner;
    cgl_color_t fill;
    cgl_color_t ring;
    cgl_color_t text;
    const cgl_gradient_t *ramp;
    uint8_t radius = b->radius;
    uint8_t bw = button__border_fit(frame, b->border_w);

    if (b->disabled != 0u)
    {
        /* Fades **half way into `corner`**, i.e. into what is behind the
           button, and the caption fades into the fill. One interpolation each,
           so there are no `dis_bg` / `dis_fg` fields to keep in step -- and,
           more importantly, the result cannot be "the same colour as the
           enabled state", which is what dimming towards `border` gave on a
           button that never set a ring colour (its `border` is its `bg`). */
        fill = cgl_color_lerp_q8(b->bg, b->corner, 128u);
        ring = cgl_color_lerp_q8(b->border, b->corner, 128u);
        text = cgl_color_lerp_q8(b->fg, fill, 160u);
        ramp = NULL;
    }
    else if (b->pressed != 0u)
    {
        fill = b->bg_press;
        ring = b->border;
        text = b->fg;
        ramp = b->grad_press;
    }
    else
    {
        fill = b->bg;
        ring = b->border;
        text = b->fg;
        ramp = b->grad;
    }

    if (radius > 1u)
    {
        cgl_canvas_fill_rect(c, frame, b->corner);
    }
    if (bw > 0u)
    {
        button__shape(c, frame, radius, NULL, ring);
    }
    inner = button__inner(frame, bw);
    if (cgl_rect_is_empty(inner))
    {
        /* The ring ate the whole button (a frame shrunk after the border was
           set). Drawing nothing would leave an unpainted frame behind, so what
           is left is an all-ring button -- the same degraded-but-visible
           promise cgl_bar makes. */
        inner = frame;
        button__shape(c, inner, radius, ramp, fill);
        if (radius > 1u)
        {
            button__cut_corners(c, frame, radius, b->corner);
        }
        return;
    }

    {
        uint8_t inner_radius = (radius > bw) ? (uint8_t)(radius - bw) : 0u;

        if (inner_radius <= 1u)
        {
            inner_radius = 0u; /* a 1 px radius is noise, not a corner */
        }
        button__shape(c, inner, inner_radius, ramp, fill);
    }
    if (radius > 1u)
    {
        button__cut_corners(c, frame, radius, b->corner);
    }

    button__draw_caption(b, c, inner, text);
}

static bool button__event(cgl_widget_t *w, const cgl_event_t *ev)
{
    cgl_button_t *b = (cgl_button_t *)w;
    cgl_rect_t hit;

    if ((ev == NULL) || (b->disabled != 0u))
    {
        return false;
    }

    switch (ev->kind)
    {
    case CGL_EV_TOUCH_DOWN:
        hit = cgl_rect_translate(w->frame, w->offset);
        if (!cgl_rect_contains_point(hit, ev->x, ev->y))
        {
            return false;
        }
        if (b->pressed == 0u)
        {
            b->pressed = 1u;
            cgl_widget_invalidate(w);
        }
        return true;

    case CGL_EV_TOUCH_MOVE:
        /* Only interesting while this button owns the touch: leaving the
           button cancels the press (and slides the highlight off), coming back
           re-arms it. A finger that never touched this button is not ours. */
        if (b->pressed == 0u)
        {
            return false;
        }
        {
            bool inside = cgl_rect_contains_point(cgl_rect_translate(w->frame, w->offset),
                                                  ev->x, ev->y);
            if (inside != (b->pressed != 0u))
            {
                b->pressed = inside ? 1u : 0u;
                cgl_widget_invalidate(w);
            }
        }
        return true;

    case CGL_EV_TOUCH_UP:
        if (b->pressed == 0u)
        {
            return false;
        }
        b->pressed = 0u;
        cgl_widget_invalidate(w);
        s_clicks++;
        if (b->on_click != NULL)
        {
            b->on_click(b, b->user);
        }
        return true;

    case CGL_EV_KEY_DOWN:
        if (b->focused == 0u)
        {
            return false; /* the keys belong to another widget (see the header) */
        }
        if (b->pressed == 0u)
        {
            b->pressed = 1u;
            cgl_widget_invalidate(w);
        }
        return true;

    case CGL_EV_KEY_UP:
        if ((b->focused == 0u) || (b->pressed == 0u))
        {
            return false;
        }
        b->pressed = 0u;
        cgl_widget_invalidate(w);
        s_clicks++;
        if (b->on_click != NULL)
        {
            b->on_click(b, b->user);
        }
        return true;

    default:
        return false;
    }
}

static const cgl_widget_vt_t button__vt = {
    /* Designated initialisers, never positional: cgl_widget_vt_t grows members
       as the framework evolves and positional initialisation silently shifts. */
    .type = "button",
    .draw = button__draw,
    .update = NULL, /* no animation of its own: the press is a state, not a tween */
    .event = button__event,
};

/* -------------------------------------------------------------------------- */
/* API                                                                        */
/* -------------------------------------------------------------------------- */

static void button__set_text(cgl_button_t *b, const char *text)
{
    uint8_t i = 0u;

    while (i < (uint8_t)CGL_CFG_BUTTON_MAX_TEXT)
    {
        b->text[i] = text[i];
        if (text[i] == '\0')
        {
            break;
        }
        i++;
    }
    b->text[CGL_CFG_BUTTON_MAX_TEXT - 1u] = '\0';
}

void cgl_button_init(cgl_button_t *b, const char *name, cgl_rect_t frame,
                     const char *text, const cgl_font_t *font,
                     cgl_color_t bg, cgl_color_t bg_press, cgl_color_t fg)
{
    cgl_widget_init(&b->base, &button__vt, name, frame);
    b->font = (font != NULL) ? font : &cgl_font_8x16;
    b->bg = bg;
    /* "Pass the same colour twice" is the caller saying "you choose": a press
       that does not change the fill is a button you cannot see yourself
       pressing. 25 % towards white reads on both a light and a dark panel,
       where 25 % towards black disappears on the dark one. */
    b->bg_press = (bg_press == bg) ? cgl_color_lerp_q8(bg, CGL_COLOR_WHITE, 64u) : bg_press;
    b->fg = fg;
    b->border = bg;
    b->corner = CGL_CFG_BG_COLOR;
    b->grad = NULL;
    b->grad_press = NULL;
    b->on_click = NULL;
    b->user = NULL;
    b->align = (uint8_t)CGL_ALIGN_CENTER;
    b->border_w = 0u;
    b->radius = 0u;
    b->press_shift = 1u;
    b->pressed = 0u;
    b->focused = 0u;
    b->disabled = 0u;
    b->text[0] = '\0';
    if (text != NULL)
    {
        button__set_text(b, text);
    }
}

void cgl_button_set_text(cgl_button_t *b, const char *text)
{
    uint8_t i;

    if ((b == NULL) || (text == NULL))
    {
        return;
    }
    /* Compare first, like cgl_label does: setting the caption it already has
       costs one pass and no damage. */
    for (i = 0u; i < (uint8_t)CGL_CFG_BUTTON_MAX_TEXT; i++)
    {
        if (b->text[i] != text[i])
        {
            button__set_text(b, text);
            cgl_widget_invalidate(&b->base);
            return;
        }
        if (text[i] == '\0')
        {
            return;
        }
    }
    /* Ran off the end without a NUL: the source is not shorter, so it differs. */
    button__set_text(b, text);
    cgl_widget_invalidate(&b->base);
}

const char *cgl_button_get_text(const cgl_button_t *b)
{
    return (b != NULL) ? b->text : "";
}

void cgl_button_set_colors(cgl_button_t *b, cgl_color_t bg, cgl_color_t bg_press,
                           cgl_color_t fg)
{
    if (b == NULL)
    {
        return;
    }
    if ((b->bg != bg) || (b->bg_press != bg_press) || (b->fg != fg))
    {
        b->bg = bg;
        b->bg_press = bg_press;
        b->fg = fg;
        cgl_widget_invalidate(&b->base);
    }
}

void cgl_button_set_border(cgl_button_t *b, cgl_color_t color, uint8_t width)
{
    if (b == NULL)
    {
        return;
    }
    if ((b->border != color) || (b->border_w != width))
    {
        b->border = color;
        b->border_w = width;
        cgl_widget_invalidate(&b->base);
    }
}

void cgl_button_set_radius(cgl_button_t *b, uint8_t radius, cgl_color_t corner)
{
    if (b == NULL)
    {
        return;
    }
    if ((b->radius != radius) || ((radius > 1u) && (b->corner != corner)))
    {
        b->radius = radius;
        b->corner = corner;
        cgl_widget_invalidate(&b->base);
    }
}

void cgl_button_set_gradient(cgl_button_t *b, const cgl_gradient_t *g)
{
    if ((b != NULL) && (b->grad != g))
    {
        b->grad = g;
        cgl_widget_invalidate(&b->base);
    }
}

void cgl_button_set_gradient_pressed(cgl_button_t *b, const cgl_gradient_t *g)
{
    if ((b != NULL) && (b->grad_press != g))
    {
        b->grad_press = g;
        cgl_widget_invalidate(&b->base);
    }
}

void cgl_button_set_align(cgl_button_t *b, cgl_align_t align)
{
    if ((b != NULL) && (b->align != (uint8_t)align))
    {
        b->align = (uint8_t)align;
        cgl_widget_invalidate(&b->base);
    }
}

void cgl_button_set_press_shift(cgl_button_t *b, uint8_t pixels)
{
    if (b == NULL)
    {
        return;
    }
    /* The shift pushes the caption towards the far corner, so it is capped at
       the border width: past that the caption would sit on the ring. */
    if (pixels > b->border_w)
    {
        pixels = b->border_w;
    }
    if (b->press_shift != pixels)
    {
        b->press_shift = pixels;
        cgl_widget_invalidate(&b->base);
    }
}

void cgl_button_set_on_click(cgl_button_t *b, cgl_button_cb_t cb, void *user)
{
    if (b != NULL)
    {
        b->on_click = cb;
        b->user = user;
    }
}

void cgl_button_set_pressed(cgl_button_t *b, bool pressed)
{
    if (b == NULL)
    {
        return;
    }
    if (b->pressed != (pressed ? 1u : 0u))
    {
        b->pressed = pressed ? 1u : 0u;
        cgl_widget_invalidate(&b->base);
    }
}

bool cgl_button_is_pressed(const cgl_button_t *b)
{
    return (b != NULL) && (b->pressed != 0u);
}

void cgl_button_set_focused(cgl_button_t *b, bool focused)
{
    if (b == NULL)
    {
        return;
    }
    if (b->focused != (focused ? 1u : 0u))
    {
        b->focused = focused ? 1u : 0u;
        /* The focused state is not drawn (that is the page's job -- it is the
           page's cursor), so nothing is invalidated here. */
    }
}

bool cgl_button_is_focused(const cgl_button_t *b)
{
    return (b != NULL) && (b->focused != 0u);
}

void cgl_button_set_disabled(cgl_button_t *b, bool disabled)
{
    if (b == NULL)
    {
        return;
    }
    if (b->disabled != (disabled ? 1u : 0u))
    {
        b->disabled = disabled ? 1u : 0u;
        if (b->disabled != 0u)
        {
            b->pressed = 0u; /* a disabled button cannot be left held down */
        }
        cgl_widget_invalidate(&b->base);
    }
}

bool cgl_button_is_disabled(const cgl_button_t *b)
{
    return (b != NULL) && (b->disabled != 0u);
}
