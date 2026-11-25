// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_slider.c
  * @brief   LCD UI framework - draggable slider widget.
  *
  *  Three things decide the shape of this file, and all three come from
  *  decisions made elsewhere in the framework rather than from taste.
  *
  *  One geometry, two directions
  *  ---------------------------
  *  `slider__m` is the widget's whole geometry: where the travel starts and
  *  ends, where the cross axis is, and the three clamped thicknesses. Drawing
  *  asks it "where is this value" and the touch path asks it "which value is
  *  this pixel", and both go through `cgl_math_frac_q8()` /
  *  `cgl_math_value_q8()` -- the framework's one pair of range mappings. That is
  *  what guarantees the handle sits exactly where a `cgl_bar` of the same range
  *  and frame would draw the same value, without either widget knowing the other
  *  exists.
  *
  *  Capsules instead of rounded rectangles
  *  --------------------------------------
  *  The groove and the handle are round-capped strokes
  *  (`cgl_canvas_line_thick()`), which are antialiased capsules already. The one
  *  arithmetic detail that matters is that a round cap extends the stroke by
  *  half its thickness at **each** end, so every length in this file is
  *  expressed as "the total extent I want" and the endpoints handed to the
  *  canvas are pulled in by half the thickness. Getting that wrong gives a
  *  slider whose handle hangs off the end of the groove by exactly
  *  `knob_thick / 2` pixels, which every reviewer sees and nobody can name.
  *
  *  Clamps happen at draw time, not in the setters
  *  ----------------------------------------------
  *  `cgl_widget_set_frame()` is public, so a page may resize a slider after
  *  configuring it. The clamps therefore read the *current* frame: the groove
  *  never pokes past the travel ends (`track_w <= knob_thick`), the handle never
  *  pokes past the frame, and a one-pixel frame still produces a drawable
  *  (degenerate) shape rather than a negative one.
  ******************************************************************************
  */
#include <cytgl/cgl_slider.h>

/* cgl_math_frac_q8() / cgl_math_value_q8() -- the two directions of the range
   mapping. They arrive through cgl_slider.h -> cgl_bar.h, but this file names
   them directly, so it says so directly (same rule as cgl_bar.c). */
#include <cytgl/cgl_math.h>

/* -------------------------------------------------------------------------- */
/* counter                                                                    */
/* -------------------------------------------------------------------------- */

static uint32_t s_range_rejected = 0u;

uint32_t cgl_slider_range_rejected(void)
{
    return s_range_rejected;
}

/* -------------------------------------------------------------------------- */
/* geometry                                                                   */
/* -------------------------------------------------------------------------- */

typedef struct
{
    int16_t lo;         /**< screen position of the travel's low coordinate  */
    int16_t hi;         /**< ...and its high one (`hi >= lo`)                 */
    int16_t cross;      /**< the cross-axis centre line, screen coordinates   */
    uint8_t invert;     /**< 1 = `vmin` sits at `hi` rather than at `lo`      */
    uint8_t track_w;    /**< groove thickness, already clamped                */
    uint8_t knob_thick; /**< handle size along the travel axis, clamped       */
    uint8_t knob_long;  /**< handle size across the travel, clamped           */
} slider__m;

static int16_t slider__clamp_i16(int32_t v, int32_t lo, int32_t hi)
{
    if (v < lo)
    {
        return (int16_t)lo;
    }
    if (v > hi)
    {
        return (int16_t)hi;
    }
    return (int16_t)v;
}

/**
 * Resolve the metrics of `s` against its **current** frame (see the file
 * comment on why the clamps live here rather than in the setters).
 *
 * `lo`/`hi` are always in ascending screen order, and `invert` says whether
 * `vmin` sits at the high end. Both of the framework's range mappings require an
 * ascending pair, so folding "which way round is this slider" into one flag
 * keeps them usable -- and it is what makes the four combinations
 * (horizontal/vertical x normal/reversed) one code path instead of four.
 *
 * The two conventions it encodes are the ones the rest of the framework already
 * uses: horizontally the low end is on the **left**, and vertically it is at the
 * **bottom** -- the same way `cgl_bar` fills (see cgl_bar_set_reverse()).
 */
static slider__m slider__metrics(const cgl_slider_t *s)
{
    cgl_rect_t f = s->base.frame;
    slider__m m;
    uint8_t vertical = (uint8_t)((s->orient == (uint8_t)CGL_BAR_VERTICAL) ? 1u : 0u);
    int16_t along = vertical ? cgl_rect_height(f) : cgl_rect_width(f);
    int16_t cross = vertical ? cgl_rect_width(f) : cgl_rect_height(f);
    int32_t lo = vertical ? (int32_t)f.y0 : (int32_t)f.x0;
    int32_t hi = vertical ? (int32_t)f.y1 : (int32_t)f.x1;
    int32_t cross0 = vertical ? (int32_t)f.x0 : (int32_t)f.y0;
    int32_t cross1 = vertical ? (int32_t)f.x1 : (int32_t)f.y1;

    if (along < 1)
    {
        along = 1;
    }
    if (cross < 1)
    {
        cross = 1;
    }
    m.cross = slider__clamp_i16(cross0 + (cross / 2), cross0, cross1);

    /* The handle must fit inside the frame along the travel axis... */
    m.knob_thick = (uint8_t)slider__clamp_i16((int32_t)s->knob_thick, 1, along);
    /* ...the groove must not be thicker than the handle (or its round caps would
       stick out past the ends of the travel) nor than the frame across it... */
    m.track_w = (uint8_t)slider__clamp_i16((int32_t)s->track_w, 1,
                                           (m.knob_thick < cross) ? m.knob_thick : cross);
    /* ...and the handle's length across the travel is the frame's unless asked. */
    if (s->knob_long == 0u)
    {
        m.knob_long = (uint8_t)cross;
    }
    else
    {
        m.knob_long = (uint8_t)slider__clamp_i16((int32_t)s->knob_long, 1, cross);
    }

    m.lo = (int16_t)(lo + (m.knob_thick / 2));
    m.hi = (int16_t)(hi - (m.knob_thick / 2));
    if (m.hi < m.lo)
    {
        /* A frame narrower than the handle: the travel collapses to its centre
           rather than inverting, so the two mappings stay consistent. */
        m.lo = slider__clamp_i16(lo + (along / 2), lo, hi);
        m.hi = m.lo;
    }

    /* `vmin` at the high end when the axis is vertical (the low end is the
       bottom) or when the caller asked for it -- exclusively. */
    m.invert = (uint8_t)(((s->reverse != 0u) != (vertical != 0u)) ? 1u : 0u);
    return m;
}

/* -------------------------------------------------------------------------- */
/* value <-> position                                                         */
/* -------------------------------------------------------------------------- */

/** Screen position of the handle's centre for the value currently held. */
static int16_t slider__pos_of(const cgl_slider_t *s, const slider__m *m)
{
    uint16_t t = cgl_math_frac_q8(s->value, s->vmin, s->vmax);

    if (m->invert != 0u)
    {
        t = (uint16_t)(256u - t);
    }
    return (int16_t)cgl_math_value_q8(m->lo, m->hi, t);
}

/** Screen position of `vmin` -- where the filled part starts. */
static int16_t slider__start_of(const slider__m *m)
{
    return (int16_t)cgl_math_value_q8(m->lo, m->hi, (m->invert != 0u) ? 256u : 0u);
}

/** The value that `pixel` (along the travel axis) means. */
static int32_t slider__value_at(const cgl_slider_t *s, const slider__m *m, int16_t pixel)
{
    uint16_t t;

    if (m->hi <= m->lo)
    {
        return s->vmin; /* degenerate travel: no fraction to speak of */
    }
    t = cgl_math_frac_q8(pixel, m->lo, m->hi);
    if (m->invert != 0u)
    {
        t = (uint16_t)(256u - t);
    }
    return cgl_math_value_q8(s->vmin, s->vmax, t);
}

static int32_t slider__clamp(const cgl_slider_t *s, int32_t value)
{
    if (value < s->vmin)
    {
        return s->vmin;
    }
    if (value > s->vmax)
    {
        return s->vmax;
    }
    return value;
}

/* -------------------------------------------------------------------------- */
/* drawing                                                                    */
/* -------------------------------------------------------------------------- */

/**
 * One round-capped stroke along the travel axis, `from`..`to`, of thickness
 * `thickness` across it.
 *
 * The endpoints are the **centres of the caps**, so the drawn extent is
 * `to - from + thickness`; a caller that cares about the extent pulls its
 * endpoints in by half the thickness itself (see the file comment).
 */
static void slider__stroke(cgl_canvas_t *c, const cgl_slider_t *s, const slider__m *m,
                           int16_t from, int16_t to, uint8_t thickness, cgl_color_t color)
{
    if (s->orient == (uint8_t)CGL_BAR_VERTICAL)
    {
        cgl_canvas_line_thick(c, m->cross, from, m->cross, to, (int16_t)thickness, color);
    }
    else
    {
        cgl_canvas_line_thick(c, from, m->cross, to, m->cross, (int16_t)thickness, color);
    }
}

/** The handle: a capsule across the travel, or a dot when it is as short as it is thick. */
static void slider__handle(cgl_canvas_t *c, const cgl_slider_t *s, const slider__m *m,
                           int16_t at, cgl_color_t color)
{
    int16_t half = (int16_t)(((int32_t)m->knob_long / 2) - ((int32_t)m->knob_thick / 2));

    if (half <= 0)
    {
        /* Radius 0 with a thickness of `knob_thick` is the framework's
           antialiased dot of that diameter (see cgl_canvas_arc()). */
        cgl_canvas_arc(c, (s->orient == (uint8_t)CGL_BAR_VERTICAL) ? m->cross : at,
                       (s->orient == (uint8_t)CGL_BAR_VERTICAL) ? at : m->cross,
                       0, (int16_t)m->knob_thick, 0u, CGL_ANGLE_TURN, color);
        return;
    }
    if (s->orient == (uint8_t)CGL_BAR_VERTICAL)
    {
        cgl_canvas_line_thick(c, (int16_t)(m->cross - half), at,
                              (int16_t)(m->cross + half), at, (int16_t)m->knob_thick, color);
    }
    else
    {
        cgl_canvas_line_thick(c, at, (int16_t)(m->cross - half),
                              at, (int16_t)(m->cross + half), (int16_t)m->knob_thick, color);
    }
}

static void slider__draw(cgl_widget_t *w, cgl_canvas_t *c)
{
    cgl_slider_t *s = (cgl_slider_t *)w;
    slider__m m;
    cgl_color_t c_track = s->track;
    cgl_color_t c_fill = s->fill;
    cgl_color_t c_knob = s->knob;
    int16_t hp;
    int16_t start;

    /* Self-clearing: the frame is the widget's background, and it is usually
       taller than the groove (see the header). */
    cgl_canvas_fill_rect(c, w->frame, s->bg);

    if (s->enabled == 0u)
    {
        /* One colour for everything, a third of the way to the background: still
           a visible shape (a control that vanishes reads as a layout bug) but
           obviously inert. Deliberately not three more colour fields -- the same
           reasoning as the button's derived disabled state. */
        c_track = cgl_color_lerp_q8(s->track, s->bg, 96u);
        c_fill = c_track;
        c_knob = c_track;
    }

    m = slider__metrics(s);
    hp = slider__pos_of(s, &m);
    start = slider__start_of(&m);

    /* Groove: the full travel, whose round caps land exactly on its two ends. */
    slider__stroke(c, s, &m, m.lo, m.hi, m.track_w, c_track);

    /* Filled part: from the `vmin` end to the handle. `hp` is the handle's
       centre, so the fill's round cap ends up hidden under the handle. */
    if (hp != start)
    {
        slider__stroke(c, s, &m, start, hp, m.track_w, c_fill);
    }

    slider__handle(c, s, &m, hp, c_knob);
}

/* -------------------------------------------------------------------------- */
/* input                                                                      */
/* -------------------------------------------------------------------------- */

/** Move to `value` because the **user** did it: repaint and tell the callback. */
static void slider__from_user(cgl_slider_t *s, int32_t value)
{
    value = slider__clamp(s, value);
    if (value == s->value)
    {
        return;
    }
    s->value = value;
    cgl_widget_invalidate(&s->base);
    if (s->on_change != NULL)
    {
        s->on_change(s, s->user);
    }
}

/** Follow the finger: take the travel-axis coordinate out of a touch point. */
static void slider__follow(cgl_slider_t *s, int16_t tx, int16_t ty)
{
    slider__m m = slider__metrics(s);
    int16_t along = (s->orient == (uint8_t)CGL_BAR_VERTICAL) ? ty : tx;

    slider__from_user(s, slider__value_at(s, &m, along));
}

static bool slider__event(cgl_widget_t *w, const cgl_event_t *ev)
{
    cgl_slider_t *s = (cgl_slider_t *)w;

    if (s->enabled == 0u)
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
        /* Anywhere on the frame grabs, and the value jumps to the finger -- see
           the note in the header on why this is not "the handle grabs". */
        s->grabbed = 1u;
        slider__follow(s, ev->x, ev->y);
        return true;

    case CGL_EV_TOUCH_MOVE:
        if (s->grabbed == 0u)
        {
            return false; /* a move that never grabbed this slider is not ours */
        }
        /* Deliberately **not** clamped to the frame: dragging past the end is how
           a user asks for "the maximum", and the value clamps in slider__from_user().
           Clamping the coordinate instead would make the handle stop tracking the
           finger, which reads as the slider being broken. */
        slider__follow(s, ev->x, ev->y);
        return true;

    case CGL_EV_TOUCH_UP:
        if (s->grabbed == 0u)
        {
            return false;
        }
        s->grabbed = 0u;
        return true;

    default:
        /* No key handling on purpose (see the header): the framework has no
           left/right key code, and inventing one here would decide for every
           page what a tap means. */
        return false;
    }
}

static const cgl_widget_vt_t slider__vt = {
    /* Designated initialisers, never positional: cgl_widget_vt_t grows members
       as the framework evolves and positional initialisation silently shifts. */
    .type = "slider",
    .draw = slider__draw,
    .update = NULL, /* nothing animates on its own: the handle follows the finger */
    .event = slider__event,
};

/* -------------------------------------------------------------------------- */
/* API                                                                        */
/* -------------------------------------------------------------------------- */

void cgl_slider_init(cgl_slider_t *s, const char *name, cgl_rect_t frame,
                     cgl_color_t bg, cgl_color_t track, cgl_color_t fill,
                     cgl_color_t knob)
{
    cgl_widget_init(&s->base, &slider__vt, name, frame);
    s->bg = bg;
    s->track = track;
    s->fill = fill;
    s->knob = knob;
    s->value = 0;
    s->vmin = 0;
    s->vmax = 100;
    s->on_change = NULL;
    s->user = NULL;
    s->orient = (uint8_t)CGL_BAR_HORIZONTAL;
    s->reverse = 0u;
    s->track_w = 2u;
    s->knob_thick = 6u;
    s->knob_long = 0u; /* 0 = span the frame across the travel */
    s->grabbed = 0u;
    s->enabled = 1u;
}

bool cgl_slider_set_range(cgl_slider_t *s, int32_t vmin, int32_t vmax)
{
    if (s == NULL)
    {
        return false;
    }
    if (vmax <= vmin)
    {
        /* Rejected and counted rather than "fixed up": a slider whose range is
           silently something else draws a plausible-looking wrong value, which
           is the hardest kind of bug to see. Same rule as cgl_bar_set_range(). */
        s_range_rejected++;
        return false;
    }
    if ((s->vmin == vmin) && (s->vmax == vmax))
    {
        return true; /* nothing to do, and nothing to damage */
    }
    s->vmin = vmin;
    s->vmax = vmax;
    /* The same value draws somewhere else once the range changed, so a range
       change always marks damage (the same rule cgl_bar_set_range() states). */
    s->value = slider__clamp(s, s->value);
    cgl_widget_invalidate(&s->base);
    return true;
}

void cgl_slider_set_value(cgl_slider_t *s, int32_t value)
{
    int32_t target;

    if (s == NULL)
    {
        return;
    }
    target = slider__clamp(s, value);
    if (target != s->value)
    {
        s->value = target;
        cgl_widget_invalidate(&s->base);
    }
    /* on_change is NOT called: this is the caller's own write (see the header). */
}

void cgl_slider_set_percent(cgl_slider_t *s, uint8_t percent)
{
    if (s == NULL)
    {
        return;
    }
    if (percent > 100u)
    {
        percent = 100u;
    }
    cgl_slider_set_value(s, cgl_math_value_q8(s->vmin, s->vmax, (uint16_t)((uint32_t)percent * 256u / 100u)));
}

int32_t cgl_slider_get_value(const cgl_slider_t *s)
{
    return (s != NULL) ? s->value : 0;
}

uint8_t cgl_slider_get_percent(const cgl_slider_t *s)
{
    if (s == NULL)
    {
        return 0u;
    }
    /* frac_q8 is 0..256 for the whole range, so 100/256 of it is 0..100 with
       both ends exact (256 * 100 / 256 == 100). */
    return (uint8_t)((cgl_math_frac_q8(s->value, s->vmin, s->vmax) * 100u) / 256u);
}

bool cgl_slider_nudge(cgl_slider_t *s, int32_t delta)
{
    int32_t before;

    if (s == NULL)
    {
        return false;
    }
    before = s->value;
    slider__from_user(s, s->value + delta);
    return s->value != before;
}

void cgl_slider_set_colors(cgl_slider_t *s, cgl_color_t bg, cgl_color_t track,
                           cgl_color_t fill, cgl_color_t knob)
{
    if (s == NULL)
    {
        return;
    }
    if ((s->bg != bg) || (s->track != track) || (s->fill != fill) || (s->knob != knob))
    {
        s->bg = bg;
        s->track = track;
        s->fill = fill;
        s->knob = knob;
        cgl_widget_invalidate(&s->base);
    }
}

void cgl_slider_set_geometry(cgl_slider_t *s, uint8_t track_w, uint8_t knob_thick,
                             uint8_t knob_long)
{
    if (s == NULL)
    {
        return;
    }
    if ((s->track_w != track_w) || (s->knob_thick != knob_thick) || (s->knob_long != knob_long))
    {
        s->track_w = track_w;
        s->knob_thick = knob_thick;
        s->knob_long = knob_long;
        cgl_widget_invalidate(&s->base);
    }
}

void cgl_slider_set_orient(cgl_slider_t *s, cgl_bar_orient_t orient)
{
    if (s == NULL)
    {
        return;
    }
    if (s->orient != (uint8_t)orient)
    {
        s->orient = (uint8_t)orient;
        cgl_widget_invalidate(&s->base);
    }
}

void cgl_slider_set_reverse(cgl_slider_t *s, bool reverse)
{
    if (s == NULL)
    {
        return;
    }
    if (s->reverse != (reverse ? 1u : 0u))
    {
        s->reverse = reverse ? 1u : 0u;
        cgl_widget_invalidate(&s->base);
    }
}

void cgl_slider_set_on_change(cgl_slider_t *s, cgl_slider_cb_t cb, void *user)
{
    if (s != NULL)
    {
        s->on_change = cb;
        s->user = user;
    }
}

void cgl_slider_set_enabled(cgl_slider_t *s, bool enabled)
{
    if (s == NULL)
    {
        return;
    }
    if (s->enabled != (enabled ? 1u : 0u))
    {
        s->enabled = enabled ? 1u : 0u;
        if (s->enabled == 0u)
        {
            /* Drop a drag in flight: the finger may still be down, and the page
               disabling the slider is the newer information -- continuing to
               follow it would move a control the user was just told is inert. */
            s->grabbed = 0u;
        }
        cgl_widget_invalidate(&s->base);
    }
}

bool cgl_slider_is_enabled(const cgl_slider_t *s)
{
    return (s != NULL) && (s->enabled != 0u);
}

bool cgl_slider_is_grabbed(const cgl_slider_t *s)
{
    return (s != NULL) && (s->grabbed != 0u);
}
