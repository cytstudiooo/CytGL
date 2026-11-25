// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_list.c
  * @brief   LCD UI framework - scrolling list with a cursor.
  ******************************************************************************
  */
#include <cytgl/cgl_list.h>

/* Pixels between the frame's left edge and a row's ink. Small, and not a config
   knob: it is one notch of padding, and a caller who wants a different inset is
   really asking for a different frame (the same argument cgl_toggle makes about
   its knob margin). */
#define LIST__LEFT_PAD 2
/* The scrollbar thumb never shrinks below this, or a 200-row list would draw a
   one-pixel sliver that reads as a rendering fault rather than as a position. */
#define LIST__MIN_THUMB 3
/* How far the disabled look fades towards the background, out of 256 -- the same
   number cgl_button.c / cgl_toggle.c / cgl_icon.c use, so "dimmed" means one thing
   in this framework. */
#define LIST__DIM_MIX 96u
/* How far an **unfocused** cursor fades towards the plain row, out of 256. Half way:
   a cursor the user cannot act on should still be visible as "this is where you
   were", which a fully dimmed one would not be. */
#define LIST__IDLE_MIX 128u

static uint32_t s_list_rejected;

uint32_t cgl_list_rejected(void)
{
    return s_list_rejected;
}

/* -------------------------------------------------------------------------- */
/* geometry                                                                   */
/* -------------------------------------------------------------------------- */

static uint8_t list__row_h(const cgl_list_t *l)
{
    return (l->row_h == 0u) ? 1u : l->row_h;
}

/**
 * Rows the frame can show, counting a partially visible last one.
 *
 * `ceil` and not `floor`, deliberately: a frame of 105 px holding 20 px rows shows
 * five whole rows and 5 px of the sixth, and the sixth *is* reachable (it is
 * clipped, not absent). Rounding it away would make the list refuse to scroll to a
 * row the user can already see the top of.
 */
static uint16_t list__visible(const cgl_list_t *l)
{
    const int16_t h = cgl_rect_height(l->base.frame);
    const uint16_t rh = (uint16_t)list__row_h(l);

    if (h <= 0)
    {
        return 0u;
    }
    return (uint16_t)(((uint16_t)h + rh - 1u) / rh);
}

/** Largest legal `first`: 0 when everything fits. */
static uint16_t list__max_first(const cgl_list_t *l)
{
    const uint16_t vis = list__visible(l);

    if ((l->count == 0u) || (l->count <= vis))
    {
        return 0u;
    }
    return (uint16_t)(l->count - vis);
}

static void list__clamp_first(cgl_list_t *l)
{
    const uint16_t mf = list__max_first(l);

    if (l->first > mf)
    {
        l->first = mf;
    }
}

/** Scroll the least amount that puts the cursor inside the view. */
static void list__ensure_visible(cgl_list_t *l)
{
    const uint16_t vis = list__visible(l);

    if ((l->selected == CGL_LIST_NONE) || (vis == 0u))
    {
        return;
    }
    if (l->selected < l->first)
    {
        l->first = l->selected;
    }
    else if ((uint32_t)l->selected >= ((uint32_t)l->first + (uint32_t)vis))
    {
        l->first = (uint16_t)((uint32_t)l->selected - (uint32_t)vis + 1u);
    }
    list__clamp_first(l);
}

/**
 * Whether the scrollbar is drawn.
 *
 * The second clause is the layout guarantee from the header: the bar is reserved
 * inside the frame's right edge, so a list that is narrower than the bar plus one
 * glyph would show a bar with no text beside it. Such a list hides the bar and
 * keeps its text -- a one-column text area is still a list, and a bar with no rows
 * next to it is not.
 */
static bool list__need_bar(const cgl_list_t *l)
{
    const uint16_t vis = list__visible(l);

    if (l->count <= vis)
    {
        return false;
    }
    return cgl_rect_width(l->base.frame) > (int16_t)((uint16_t)CGL_CFG_LIST_BAR_W + (uint16_t)l->font->width);
}

/** The item index at screen row `y`, or `CGL_LIST_NONE`. */
static uint16_t list__row_at(const cgl_list_t *l, int16_t y)
{
    const cgl_rect_t f = l->base.frame;
    uint32_t i;
    uint32_t idx;

    if ((y < f.y0) || (y > f.y1))
    {
        return CGL_LIST_NONE;
    }
    i = (uint32_t)((int32_t)(y - f.y0) / (int32_t)list__row_h(l));
    idx = (uint32_t)l->first + i;
    if (idx >= (uint32_t)l->count)
    {
        return CGL_LIST_NONE;
    }
    return (uint16_t)idx;
}

/* -------------------------------------------------------------------------- */
/* draw                                                                       */
/* -------------------------------------------------------------------------- */

typedef struct
{
    cgl_color_t bg;     /**< plain row background                          */
    cgl_color_t fg;     /**< plain row text                                */
    cgl_color_t bg_sel; /**< cursor row background (after focus + disabled) */
    cgl_color_t fg_sel; /**< cursor row text                               */
    cgl_color_t bar;    /**< scrollbar thumb                               */
} list__palette;

/**
 * The colours this frame is actually drawn with: `disabled` fades everything
 * towards `bg`, and an unfocused cursor fades half way towards the plain row. Both
 * are **derived** rather than configured, and deliberately so: the alternative --
 * four more colour fields -- is what makes "disabled" silently identical to
 * "enabled" on the day a page forgets to set them, which is the argument
 * `cgl_button.h` records for its own disabled state.
 */
static list__palette list__pal(const cgl_list_t *l)
{
    list__palette p;

    p.bg = l->bg;
    p.fg = l->fg;
    p.fg_sel = l->fg_sel;
    p.bg_sel = (l->focused != 0u) ? l->bg_sel : cgl_color_lerp_q8(l->bg_sel, l->bg, LIST__IDLE_MIX);
    if (l->focused == 0u)
    {
        p.fg_sel = cgl_color_lerp_q8(l->fg_sel, l->fg, LIST__IDLE_MIX);
    }
    p.bar = l->bar;

    if (l->disabled != 0u)
    {
        p.fg = cgl_color_lerp_q8(p.fg, l->bg, LIST__DIM_MIX);
        p.fg_sel = cgl_color_lerp_q8(p.fg_sel, l->bg, LIST__DIM_MIX);
        p.bg_sel = cgl_color_lerp_q8(p.bg_sel, l->bg, LIST__DIM_MIX);
        p.bar = cgl_color_lerp_q8(p.bar, l->bg, LIST__DIM_MIX);
    }
    return p;
}

static void list__draw(cgl_widget_t *w, cgl_canvas_t *c)
{
    cgl_list_t *l = (cgl_list_t *)w;
    const cgl_rect_t saved = cgl_canvas_get_clip(c);
    const uint8_t rh = list__row_h(l);
    list__palette pal;
    uint16_t vis;
    uint16_t drawn;
    uint16_t i;
    bool bar;
    int16_t text_x;
    int16_t ink_x1;

    /* Self-clearing: the frame is this widget's bounding box and the framework
       gives it no background to show through (see the CytGL manual, section 16.1). */
    cgl_canvas_fill_rect(c, w->frame, l->bg);

    if ((l->count == 0u) || (l->items == NULL) || (l->font == NULL))
    {
        return; /* an empty list is a background, not an error */
    }

    pal = list__pal(l);
    vis = list__visible(l);
    bar = list__need_bar(l);
    text_x = (int16_t)(w->frame.x0 + LIST__LEFT_PAD);
    ink_x1 = (int16_t)(w->frame.x1 - (bar ? (int16_t)CGL_CFG_LIST_BAR_W : 0));

    /* The cursor's plate, one fill instead of one per row: every other row keeps
       the background the frame was filled with above. */
    if ((l->selected != CGL_LIST_NONE) && (l->selected >= l->first) &&
        ((uint32_t)l->selected < ((uint32_t)l->first + (uint32_t)vis)))
    {
        const int16_t ry0 = (int16_t)(w->frame.y0 + (int16_t)((uint32_t)(l->selected - l->first) * rh));
        int16_t ry1 = (int16_t)(ry0 + (int16_t)rh - 1);

        if (ry1 > w->frame.y1)
        {
            ry1 = w->frame.y1;
        }
        cgl_canvas_fill_rect(c, cgl_rect(w->frame.x0, ry0, w->frame.x1, ry1), pal.bg_sel);
    }

    drawn = (uint16_t)((l->count - l->first < vis) ? (l->count - l->first) : vis);
    for (i = 0u; i < drawn; i++)
    {
        const uint16_t idx = (uint16_t)(l->first + i);
        const cgl_list_item_t *it = &l->items[idx];
        const int16_t ry0 = (int16_t)(w->frame.y0 + (int16_t)((uint32_t)i * rh));
        int16_t ry1 = (int16_t)(ry0 + (int16_t)rh - 1);
        const bool sel = (idx == l->selected);
        const cgl_color_t ink = sel ? pal.fg_sel : pal.fg;
        int16_t tx = text_x;
        int16_t ty;

        if (ry1 > w->frame.y1)
        {
            ry1 = w->frame.y1;
        }
        /* Clip this row to its own slice of the list before drawing it: a font
           taller than the row height (which the caller may well ask for) would
           otherwise bleed over the row below, and the row below is drawn *after*
           it, so the damage would be "the text of row 4 pointing into row 5" --
           visible and wrong. Restoring the frame clip afterwards is what makes the
           scrollbar and the next row independent of this. */
        cgl_canvas_set_clip(c, cgl_rect_intersect(saved, cgl_rect(w->frame.x0, ry0, ink_x1, ry1)));

        if (it->icon != NULL)
        {
            const int16_t iw = cgl_icon_mask_w(it->icon, 1u);
            const int16_t ih = cgl_icon_mask_h(it->icon, 1u);

            /* Scale 1: a row's icon is a property of the row (see cgl_list.h), and
               the icon is centred on the row, clamped so a too-tall glyph starts at
               the row's top rather than above it. */
            ty = (int16_t)(ry0 + (((int16_t)rh - ih) / 2));
            if (ty < ry0)
            {
                ty = ry0;
            }
            cgl_icon_draw_mask(c, it->icon, tx, ty, 1u, ink);
            tx = (int16_t)(tx + iw + (int16_t)l->gap);
        }

        ty = (int16_t)(ry0 + ((int16_t)rh - (int16_t)l->font->height) / 2);
        if (ty < ry0)
        {
            ty = ry0;
        }
        (void)cgl_font_draw_text(c, l->font, tx, ty, it->text, ink);
    }
    cgl_canvas_set_clip(c, saved);

    if (bar)
    {
        const int16_t th = cgl_rect_height(w->frame);
        int16_t thumb = (int16_t)(((int32_t)th * (int32_t)vis) / (int32_t)l->count);
        int16_t y0 = w->frame.y0;

        if (thumb < LIST__MIN_THUMB)
        {
            thumb = LIST__MIN_THUMB;
        }
        if (thumb > th)
        {
            thumb = th;
        }
        if (l->count > vis)
        {
            y0 = (int16_t)(w->frame.y0 + (int16_t)(((int32_t)(th - thumb) * (int32_t)l->first) /
                                                   (int32_t)(l->count - vis)));
        }
        cgl_canvas_fill_rect(c,
                             cgl_rect((int16_t)(w->frame.x1 - (int16_t)CGL_CFG_LIST_BAR_W + 1),
                                      y0, w->frame.x1, (int16_t)(y0 + thumb - 1)),
                             pal.bar);
    }
}

/* -------------------------------------------------------------------------- */
/* input                                                                      */
/* -------------------------------------------------------------------------- */

static void list__fire(cgl_list_t *l)
{
    if (l->on_select != NULL)
    {
        l->on_select(l, l->user);
    }
}

static bool list__event(cgl_widget_t *w, const cgl_event_t *ev)
{
    cgl_list_t *l = (cgl_list_t *)w;

    if ((ev == NULL) || (l->disabled != 0u))
    {
        return false;
    }

    switch (ev->kind)
    {
    case CGL_EV_TOUCH_DOWN:
        if (!cgl_rect_contains_point(cgl_rect_translate(w->frame, w->offset), ev->x, ev->y))
        {
            return false;
        }
        l->pressed = 1u;
        l->moved = 0u;
        l->scroll = 0;
        l->drag_y = ev->y;
        l->drag_first = l->first;
        {
            const uint16_t idx = list__row_at(l, ev->y);

            /* The cursor follows the finger down, not up: a list that only reacts
               on release reads as "the tap did not register" for the ~80 ms the
               finger is down, which is the whole difference between a list that
               feels alive and one that does not. */
            if (idx != CGL_LIST_NONE)
            {
                l->selected = idx;
                cgl_widget_invalidate(w);
            }
        }
        return true;

    case CGL_EV_TOUCH_MOVE:
        if (l->pressed == 0u)
        {
            return false; /* a finger that never touched this list is not ours */
        }
        {
            const int16_t rh = (int16_t)list__row_h(l);
            const int32_t delta = (int32_t)ev->y - (int32_t)l->drag_y;
            int32_t nf;

            l->scroll = (int16_t)((delta > 32767) ? 32767 : ((delta < -32768) ? -32768 : delta));
            /* Past half a row the gesture is a scroll, and the release will not
               pick anything. Note that the *view* only moves on a whole row
               (below), so between those two thresholds the finger has committed to
               scrolling while the picture has not moved yet -- which is right: the
               picture moves when the finger has earned a row, and the pick is
               cancelled when the finger has shown its intent. */
            if ((delta > (int32_t)(rh / 2)) || (delta < -(int32_t)(rh / 2)))
            {
                l->moved = 1u;
            }
            nf = (int32_t)l->drag_first - (delta / rh);
            if (nf < 0)
            {
                nf = 0;
            }
            if (nf > (int32_t)list__max_first(l))
            {
                nf = (int32_t)list__max_first(l);
            }
            if ((uint16_t)nf != l->first)
            {
                l->first = (uint16_t)nf;
                cgl_widget_invalidate(w);
            }
        }
        return true;

    case CGL_EV_TOUCH_UP:
        if (l->pressed == 0u)
        {
            return false;
        }
        l->pressed = 0u;
        if ((l->moved == 0u) &&
            cgl_rect_contains_point(cgl_rect_translate(w->frame, w->offset), ev->x, ev->y))
        {
            const uint16_t idx = list__row_at(l, ev->y);

            /* `drag_y` doubles as "the row the touch went down in": while `moved`
               is clear the view has not shifted by a whole row, so the row under
               the original y is still the same row. That is why this needs no
               second field to remember the down row. */
            if ((idx != CGL_LIST_NONE) && (idx == list__row_at(l, l->drag_y)))
            {
                list__fire(l);
            }
        }
        return true;

    default:
        /* Keys are deliberately **not** consumed: the framework has no key codes,
           so "which key is up" is the page's question, not this widget's (see the
           header). Returning false keeps the event available to whoever does know,
           and it is the same call cgl_toggle makes for KEY_DOWN. */
        return false;
    }
}

static const cgl_widget_vt_t list__vt = {
    /* Designated initialisers, never positional (see cgl_widget_vt_t). */
    .type = "list",
    .draw = list__draw,
    .update = NULL, /* whole-row scrolling needs no tween -- see the header */
    .event = list__event,
};

/* -------------------------------------------------------------------------- */
/* API                                                                        */
/* -------------------------------------------------------------------------- */

void cgl_list_init(cgl_list_t *l, const char *name, cgl_rect_t frame,
                   const cgl_font_t *font,
                   cgl_color_t bg, cgl_color_t fg,
                   cgl_color_t bg_sel, cgl_color_t fg_sel,
                   cgl_color_t bar)
{
    cgl_widget_init(&l->base, &list__vt, name, frame);
    l->font = (font != NULL) ? font : &cgl_font_8x16;
    l->items = NULL;
    l->count = 0u;
    l->selected = CGL_LIST_NONE;
    l->first = 0u;
    l->drag_first = 0u;
    l->bg = bg;
    l->fg = fg;
    l->bg_sel = bg_sel;
    l->fg_sel = fg_sel;
    l->bar = bar;
    l->on_select = NULL;
    l->user = NULL;
    l->drag_y = 0;
    l->scroll = 0;
    l->row_h = (uint8_t)(l->font->height + 4u);
    l->gap = 4u;
    l->focused = 0u;
    l->disabled = 0u;
    l->pressed = 0u;
    l->moved = 0u;
}

void cgl_list_set_items(cgl_list_t *l, const cgl_list_item_t *items, uint16_t count)
{
    if ((items == NULL) && (count > 0u))
    {
        s_list_rejected++;
        return; /* keep what we had: "no rows" and "forgot the rows" differ */
    }
    l->items = items;
    l->count = count;

    /* Clamps, not refusals: a refresh that returns fewer rows is normal, and
       jumping the cursor to the top on every refresh is the defect this avoids. */
    if (l->selected != CGL_LIST_NONE)
    {
        if (count == 0u)
        {
            l->selected = CGL_LIST_NONE;
        }
        else if (l->selected >= count)
        {
            l->selected = (uint16_t)(count - 1u);
        }
    }
    list__clamp_first(l);
    list__ensure_visible(l);
    cgl_widget_invalidate(&l->base);
}

uint16_t cgl_list_count(const cgl_list_t *l)
{
    return l->count;
}

void cgl_list_set_colors(cgl_list_t *l, cgl_color_t bg, cgl_color_t fg,
                         cgl_color_t bg_sel, cgl_color_t fg_sel, cgl_color_t bar)
{
    if ((l->bg != bg) || (l->fg != fg) || (l->bg_sel != bg_sel) ||
        (l->fg_sel != fg_sel) || (l->bar != bar))
    {
        l->bg = bg;
        l->fg = fg;
        l->bg_sel = bg_sel;
        l->fg_sel = fg_sel;
        l->bar = bar;
        cgl_widget_invalidate(&l->base);
    }
}

void cgl_list_set_row_height(cgl_list_t *l, uint8_t row_h)
{
    const uint8_t rh = (row_h == 0u) ? 1u : row_h;

    if (l->row_h != rh)
    {
        l->row_h = rh;
        list__clamp_first(l);
        list__ensure_visible(l);
        cgl_widget_invalidate(&l->base);
    }
}

void cgl_list_set_font(cgl_list_t *l, const cgl_font_t *font)
{
    const cgl_font_t *f = (font != NULL) ? font : &cgl_font_8x16;

    if (l->font != f)
    {
        l->font = f;
        /* Adopt the font's natural row height. A caller that wants both calls this
           after the font -- last call wins, no "explicitly set" flag to go stale. */
        l->row_h = (uint8_t)(f->height + 4u);
        list__clamp_first(l);
        list__ensure_visible(l);
        cgl_widget_invalidate(&l->base);
    }
}

void cgl_list_set_icon_gap(cgl_list_t *l, uint8_t gap)
{
    if (l->gap != gap)
    {
        l->gap = gap;
        cgl_widget_invalidate(&l->base);
    }
}

void cgl_list_select(cgl_list_t *l, uint16_t index)
{
    uint16_t before_first = l->first;
    uint16_t before_sel = l->selected;

    if (index == CGL_LIST_NONE)
    {
        l->selected = CGL_LIST_NONE;
    }
    else if (index >= l->count)
    {
        s_list_rejected++; /* past the end: the cursor stays where it was */
        return;
    }
    else
    {
        l->selected = index;
    }
    list__ensure_visible(l);
    if ((l->selected != before_sel) || (l->first != before_first))
    {
        cgl_widget_invalidate(&l->base);
    }
}

uint16_t cgl_list_selected(const cgl_list_t *l)
{
    return l->selected;
}

uint16_t cgl_list_first_visible(const cgl_list_t *l)
{
    return l->first;
}

uint16_t cgl_list_visible_count(const cgl_list_t *l)
{
    return list__visible(l);
}

void cgl_list_move(cgl_list_t *l, int delta)
{
    const uint16_t before_first = l->first;
    const uint16_t before_sel = l->selected;
    const uint16_t vis = list__visible(l);

    if ((l->count == 0u) || (delta == 0) || (vis == 0u))
    {
        return;
    }

    if (l->selected == CGL_LIST_NONE)
    {
        /* The first move after a page opens adopts a cursor rather than doing
           nothing: moving "down" lands on the top visible row, moving "up" on the
           bottom one, and neither can run off the end. */
        if (delta > 0)
        {
            l->selected = l->first;
        }
        else
        {
            const uint32_t last = (uint32_t)l->first + (uint32_t)vis - 1u;

            l->selected = (last < (uint32_t)l->count) ? (uint16_t)last : (uint16_t)(l->count - 1u);
        }
    }
    else
    {
        int32_t t = (int32_t)l->selected + delta;

        if (t < 0)
        {
            t = 0;
        }
        if (t > (int32_t)(l->count - 1u))
        {
            t = (int32_t)(l->count - 1u);
        }
        l->selected = (uint16_t)t;
    }

    list__ensure_visible(l);
    if ((l->selected != before_sel) || (l->first != before_first))
    {
        cgl_widget_invalidate(&l->base);
    }
}

void cgl_list_move_page(cgl_list_t *l, int pages)
{
    const int vis = (int)list__visible(l);

    if ((pages != 0) && (vis != 0))
    {
        cgl_list_move(l, (int)(pages * vis));
    }
}

void cgl_list_scroll(cgl_list_t *l, int delta)
{
    const int32_t nf = (int32_t)l->first + delta;
    uint16_t clamped;

    if (delta == 0)
    {
        return;
    }
    if (nf <= 0)
    {
        clamped = 0u;
    }
    else if (nf >= (int32_t)list__max_first(l))
    {
        clamped = list__max_first(l);
    }
    else
    {
        clamped = (uint16_t)nf;
    }
    if (clamped != l->first)
    {
        l->first = clamped;
        cgl_widget_invalidate(&l->base);
    }
}

void cgl_list_activate(cgl_list_t *l)
{
    if ((l->selected == CGL_LIST_NONE) || (l->selected >= l->count))
    {
        return;
    }
    list__fire(l);
}

void cgl_list_set_on_select(cgl_list_t *l, cgl_list_cb_t cb, void *user)
{
    l->on_select = cb;
    l->user = user;
}

void cgl_list_set_focused(cgl_list_t *l, bool focused)
{
    const uint8_t f = focused ? 1u : 0u;

    if (l->focused != f)
    {
        l->focused = f;
        cgl_widget_invalidate(&l->base);
    }
}

bool cgl_list_is_focused(const cgl_list_t *l)
{
    return l->focused != 0u;
}

void cgl_list_set_disabled(cgl_list_t *l, bool disabled)
{
    const uint8_t d = disabled ? 1u : 0u;

    if (l->disabled != d)
    {
        l->disabled = d;
        cgl_widget_invalidate(&l->base);
    }
}

bool cgl_list_is_disabled(const cgl_list_t *l)
{
    return l->disabled != 0u;
}
