// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_toggle.c
  * @brief   LCD UI framework - animated on/off switch.
  *
  *  One tween drives two interpolations
  *  -----------------------------------
  *  `anim.value` (0..256) is the flip's progress and nothing else. The knob's
  *  position is `cgl_math_value_q8()` over it and the track's colour is
  *  `cgl_color_lerp_q8()` over it, in the same order the frame is drawn. Neither
  *  keeps a copy of "how far along we are", so "the knob says on while the track
  *  still says off" is not a state this widget can be in.
  *
  *  A snap is an animation of zero length
  *  -------------------------------------
  *  `animate = false` does not take a second code path in `draw`: it starts the
  *  same tween with a duration of 0 and finishes it at once
  *  (`cgl_anim_start()` + `cgl_anim_finish()`), exactly the trick `cgl_bar`
  *  uses for "put the drawn value on target with no tween in flight". One
  *  drawing path means the snapped frame and the last frame of an animation are
  *  the same pixels -- which is the thing a page would otherwise notice when a
  *  saved setting is restored.
  *
  *  Fully off and fully on leave no half pixel
  *  ------------------------------------------
  *  `cgl_anim` clamps the eased value into `[from, to]`, so the knob's centre
  *  lands exactly on the two travel ends. Both of those were already inset by
  *  the knob's radius, so the handle touches the inside of the capsule at both
  *  ends and never pokes out of it.
  ******************************************************************************
  */
#include <cytgl/cgl_toggle.h>

/* cgl_math_value_q8() -- the knob's position along the travel. It arrives
   through cgl_toggle.h -> cgl_widget.h -> cgl_canvas.h -> cgl_math.h, but this
   file names it directly, so it says so directly (same rule as cgl_bar.c). */
#include <cytgl/cgl_math.h>

/* How far the knob is inset from the capsule's edge, in pixels. Not a config
   knob: it is what makes the handle *look* inset on a 20 px switch, and a caller
   who wants a different ring size is really asking for a different frame. */
#define TOGGLE__KNOB_MARGIN 2

/* -------------------------------------------------------------------------- */
/* geometry                                                                   */
/* -------------------------------------------------------------------------- */

typedef struct
{
    int16_t x0;   /**< centre of the capsule's left cap                      */
    int16_t x1;   /**< centre of the capsule's right cap                     */
    int16_t cy;   /**< the capsule's centre line                             */
    uint8_t d;    /**< capsule thickness (= the travel diameter)             */
    uint8_t knob; /**< knob diameter                                         */
} toggle__m;

/**
 * The capsule's geometry, fought out with the **current** frame (a page may
 * resize the widget after configuring it, and a remembered geometry would be a
 * promise about a rectangle that no longer exists).
 *
 * A frame taller than it is wide has no capsule to draw; the thickness collapses
 * to the width and the travel collapses to a point, which is the degenerate shape
 * rather than a negative one.
 */
static toggle__m toggle__metrics(const cgl_toggle_t *t)
{
    cgl_rect_t f = t->base.frame;
    toggle__m m;
    int16_t w = cgl_rect_width(f);
    int16_t h = cgl_rect_height(f);
    int16_t d = (h < w) ? h : w;

    if (w < 1)
    {
        w = 1;
    }
    if (h < 1)
    {
        h = 1;
    }
    if (d < 1)
    {
        d = 1;
    }

    m.d = (uint8_t)((d > 255) ? 255 : d);
    m.cy = (int16_t)(f.y0 + (h / 2));
    m.x0 = (int16_t)(f.x0 + (m.d / 2));
    m.x1 = (int16_t)(f.x1 - (m.d / 2));
    if (m.x1 < m.x0)
    {
        m.x1 = m.x0; /* taller than wide: the knob only has one place to be */
    }
    {
        int16_t k = (int16_t)(m.d - (2 * TOGGLE__KNOB_MARGIN));

        m.knob = (uint8_t)((k < 2) ? 2 : k);
    }
    return m;
}

/* -------------------------------------------------------------------------- */
/* state                                                                      */
/* -------------------------------------------------------------------------- */

/** Put the drawn progress exactly on `target` with no tween in flight. */
static void toggle__snap(cgl_toggle_t *t, int32_t target)
{
    /* Public-API only, deliberately: a caller may hand the toggle to code that
       also drives tweens, and poking at cgl_anim_t internals here would be the
       one place that assumes nobody else touches `anim`. */
    cgl_anim_start(&t->anim, target, target, 0u, CGL_EASE_LINEAR);
    cgl_anim_finish(&t->anim);
}

static void toggle__set(cgl_toggle_t *t, bool on, bool animate)
{
    int32_t target = on ? 256 : 0;

    if (t->on == (on ? 1u : 0u))
    {
        return; /* no state change: no damage, no callback, no tween */
    }
    t->on = on ? 1u : 0u;

    if (!animate)
    {
        toggle__snap(t, target);
    }
    else if (t->anim.value == target)
    {
        toggle__snap(t, target); /* already drawn there (a re-entrant flip) */
    }
    else
    {
        cgl_anim_start(&t->anim, t->anim.value, target, CGL_CFG_TOGGLE_MS,
                       CGL_EASE_OUT_CUBIC);
    }
    cgl_widget_invalidate(&t->base);
    if (t->on_change != NULL)
    {
        t->on_change(t, t->user);
    }
}

/* -------------------------------------------------------------------------- */
/* draw                                                                       */
/* -------------------------------------------------------------------------- */

static void toggle__draw(cgl_widget_t *w, cgl_canvas_t *c)
{
    cgl_toggle_t *t = (cgl_toggle_t *)w;
    toggle__m m = toggle__metrics(t);
    uint16_t p = (uint16_t)t->anim.value;
    cgl_color_t track;
    cgl_color_t knob = t->knob;
    int16_t kx;

    if (p > 256u)
    {
        p = 256u;
    }

    /* Self-clearing: the frame is the widget's bounding box, and the corners
       outside the capsule keep this colour (see the header). */
    cgl_canvas_fill_rect(c, w->frame, t->bg);

    track = cgl_color_lerp_q8(t->off_track, t->on_track, p);
    if (t->enabled == 0u)
    {
        /* Same derived disabled look as the slider: one colour for everything,
           a third of the way to the background. */
        track = cgl_color_lerp_q8(track, t->bg, 96u);
        knob = track;
    }

    /* The capsule: a round-capped stroke whose caps are the two travel ends, so
       the drawn shape *is* the track the knob runs on. */
    cgl_canvas_line_thick(c, m.x0, m.cy, m.x1, m.cy, (int16_t)m.d, track);

    kx = (int16_t)cgl_math_value_q8(m.x0, m.x1, p);
    /* Radius 0 with a thickness of `m.knob` is the framework's antialiased dot of
       that diameter (see cgl_canvas_arc()). */
    cgl_canvas_arc(c, kx, m.cy, 0, (int16_t)m.knob, 0u, CGL_ANGLE_TURN, knob);
}

static void toggle__update(cgl_widget_t *w, uint32_t dt_ms)
{
    cgl_toggle_t *t = (cgl_toggle_t *)w;

    if (!cgl_anim_running(&t->anim))
    {
        return;
    }
    /* The tween returns true when the drawn progress changed, which is exactly
       the condition under which the pixels can change. */
    if (cgl_anim_tick(&t->anim, dt_ms))
    {
        cgl_widget_invalidate(w);
    }
}

/* -------------------------------------------------------------------------- */
/* input                                                                      */
/* -------------------------------------------------------------------------- */

static bool toggle__event(cgl_widget_t *w, const cgl_event_t *ev)
{
    cgl_toggle_t *t = (cgl_toggle_t *)w;

    if (t->enabled == 0u)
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
        t->grabbed = 1u;
        return true;

    case CGL_EV_TOUCH_UP:
        if (t->grabbed == 0u)
        {
            return false;
        }
        t->grabbed = 0u;
        /* Only a release **inside** flips: sliding off the switch cancels, the
           same rule the button follows. */
        if (cgl_rect_contains_point(cgl_rect_translate(w->frame, w->offset), ev->x, ev->y))
        {
            toggle__set(t, (t->on == 0u), true);
        }
        return true;

    case CGL_EV_KEY_UP:
        if (t->focused == 0u)
        {
            return false; /* the keys belong to another widget */
        }
        toggle__set(t, (t->on == 0u), true);
        return true;

    default:
        /* KEY_DOWN is deliberately **not** consumed: the toggle has no pressed
           appearance to show for it (see the header), so swallowing it would
           only stop some other widget from doing something useful with it. */
        return false;
    }
}

static const cgl_widget_vt_t toggle__vt = {
    /* Designated initialisers, never positional: cgl_widget_vt_t grows members
       as the framework evolves and positional initialisation silently shifts. */
    .type = "toggle",
    .draw = toggle__draw,
    .update = toggle__update,
    .event = toggle__event,
};

/* -------------------------------------------------------------------------- */
/* API                                                                        */
/* -------------------------------------------------------------------------- */

void cgl_toggle_init(cgl_toggle_t *t, const char *name, cgl_rect_t frame,
                     cgl_color_t bg, cgl_color_t off_track, cgl_color_t on_track,
                     cgl_color_t knob)
{
    cgl_widget_init(&t->base, &toggle__vt, name, frame);
    /* init() leaves value at 0, which is "fully off" -- consistent with
       `on = 0` below, so a fresh toggle is already showing the right thing. */
    cgl_anim_init(&t->anim);
    t->bg = bg;
    t->off_track = off_track;
    t->on_track = on_track;
    t->knob = knob;
    t->on_change = NULL;
    t->user = NULL;
    t->on = 0u;
    t->enabled = 1u;
    t->focused = 0u;
    t->grabbed = 0u;
}

void cgl_toggle_set_on(cgl_toggle_t *t, bool on, bool animate)
{
    if (t != NULL)
    {
        toggle__set(t, on, animate);
    }
}

void cgl_toggle_flip(cgl_toggle_t *t)
{
    if (t != NULL)
    {
        toggle__set(t, (t->on == 0u), true);
    }
}

bool cgl_toggle_is_on(const cgl_toggle_t *t)
{
    return (t != NULL) && (t->on != 0u);
}

bool cgl_toggle_is_animating(const cgl_toggle_t *t)
{
    return (t != NULL) && cgl_anim_running(&t->anim);
}

uint16_t cgl_toggle_shown_q8(const cgl_toggle_t *t)
{
    int32_t v;

    if (t == NULL)
    {
        return 0u;
    }
    v = cgl_anim_value(&t->anim);
    if (v < 0)
    {
        return 0u;
    }
    return (v > 256) ? 256u : (uint16_t)v;
}

void cgl_toggle_set_colors(cgl_toggle_t *t, cgl_color_t bg, cgl_color_t off_track,
                           cgl_color_t on_track, cgl_color_t knob)
{
    if (t == NULL)
    {
        return;
    }
    if ((t->bg != bg) || (t->off_track != off_track) || (t->on_track != on_track) ||
        (t->knob != knob))
    {
        t->bg = bg;
        t->off_track = off_track;
        t->on_track = on_track;
        t->knob = knob;
        cgl_widget_invalidate(&t->base);
    }
}

void cgl_toggle_set_on_change(cgl_toggle_t *t, cgl_toggle_cb_t cb, void *user)
{
    if (t != NULL)
    {
        t->on_change = cb;
        t->user = user;
    }
}

void cgl_toggle_set_enabled(cgl_toggle_t *t, bool enabled)
{
    if (t == NULL)
    {
        return;
    }
    if (t->enabled != (enabled ? 1u : 0u))
    {
        t->enabled = enabled ? 1u : 0u;
        if (t->enabled == 0u)
        {
            t->grabbed = 0u; /* the page disabling it is the newer information */
        }
        cgl_widget_invalidate(&t->base);
    }
}

bool cgl_toggle_is_enabled(const cgl_toggle_t *t)
{
    return (t != NULL) && (t->enabled != 0u);
}

void cgl_toggle_set_focused(cgl_toggle_t *t, bool focused)
{
    if (t != NULL)
    {
        /* Not drawn: the focus ring is the page's business (it is the page's
           cursor), so nothing is invalidated here -- the same rule the button
           states. */
        t->focused = focused ? 1u : 0u;
    }
}

bool cgl_toggle_is_focused(const cgl_toggle_t *t)
{
    return (t != NULL) && (t->focused != 0u);
}
