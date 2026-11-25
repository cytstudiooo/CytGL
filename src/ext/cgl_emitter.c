// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_emitter.c
  * @brief   Programmable screen-space particle emitter: spawn, integrate,
  *          collide, age, and the colour ramp over life. Pure integer, no libm,
  *          no heap, no division in the per-particle hot path.
  *
  *  Read `cgl_emitter.h` first: it carries the reasoning (why a second particle
  *  module, why Q12.4, why the record is 16 bytes, why the descriptor is a struct).
  *  This file is the implementation and the tuning.
  *
  *  The five things that are easy to get wrong here
  *  -----------------------------------------------
  *  1. **The colour ramp must interpolate per channel, not per packed word.**
  *     RGB565 packs three fields side by side in one `uint16_t` with no carry room
  *     between them, and a linear interpolation of the *packed* value lets the red
  *     field's borrow walk into the green field. It is the same class of bug as the
  *     one `cgl_blur.c` documents for the box-blur average -- see
  *     `cgl_emitter__lerp565()`, which is written per channel for that reason.
  *  2. **A bounce has to choose the face it came in through**, not the nearest
  *     face. A 60 Hz particle at 6 px/step inside an 8 px floor plank is nearer the
  *     far side than the near one, so "reflect about the closest face" ejects it
  *     *downwards*, i.e. straight through the floor. See `cgl_emitter__resolve()`.
  *  3. **`>>` on a negative value is `floor`, `/` is truncation.** Drag is written
  *     as `v - (v >> n)` on purpose; the negative branch then damps a hair harder
  *     than the positive one, which over a 40 step puff is a sub-pixel asymmetry
  *     rather than the visible curve a truncating-shift version produces.
  *  4. **A spawn origin is clamped, a spawn is not rejected.** A page that puts a
  *     nozzle outside the Q12.4 window gets legal coordinates and an emitter at the
  *     edge of the world, not wrapped particles flying backwards.
  *  5. **The bounds cull must be the outermost box.** A page that culls to the
  *     panel and then puts a floor collider below it reaps every spark one step
  *     before it lands -- the spark falls, vanishes, and nothing in the picture says
  *     why. `cgl_emitter_set_bounds()` says so; this is where it would bite.
  ******************************************************************************
  */
#include <ext/cgl_emitter.h>

#include <string.h>

/* The off switch (see cgl_emitter_config.h). The normal way not to pay for this
   module is to not link it -- that needs no macro. It is NOT enough for a build
   that collects its sources per directory (this repository's own firmware build
   does exactly that), because such a build compiles this file whether or not
   anybody calls into it; `CGL_CFG_EMITTER 0` is what makes "we do not want this
   effect" cost nothing there. The whole translation unit is inside, so what the
   compiler emits is an empty object. */
#if CGL_CFG_EMITTER

/* -------------------------------------------------------------------------- */
/* Tuning: simulation feel                                                    */
/* -------------------------------------------------------------------------- */

/**
 * A bounce slower than this parks the particle (`CGL_EMITTER_PF_RESTING`).
 *
 * Q12.4, so 24 is 1.5 px per step. It exists because a particle that keeps
 * bouncing off a floor with restitution 128 does not stop: each bounce halves the
 * speed, but "halving" of a 1/16 px step never reaches zero, and the result is a
 * spark that shivers on the floor forever. The threshold is where the shiver
 * becomes visible *and* where it matters -- below 1.5 px/step a spark is inside one
 * pixel of its resting place, so freezing it is not a visible event.
 */
#define CGL_EMITTER_SETTLE_Q4 24

/**
 * Tries to place a particle inside the emission disc before giving up and putting
 * it at the centre.
 *
 * The disc is filled by **rejection sampling in the square that bounds it**: draw
 * `(x, y)` uniformly in `+-r` and keep it when `x^2 + y^2 <= r^2`. That is exact
 * and needs no square root, at the cost of `4/pi = 1.27` draws per particle on
 * average and a `(1 - pi/4)^n` tail. Four tries is 0.2 % of particles landing at
 * the centre instead of uniform -- invisible, bounded, and much cheaper than the
 * `sqrt(u)` method, which is exact but is a square root per spawn.
 *
 * The alternative that was rejected: `r * u` without the square root. It is
 * everything clustered at the centre -- the classic "the fire is being emitted
 * from a point again, why does the shape do nothing" -- and it is *not* visible as
 * a bug, only as an effect that is subtly not what was asked for.
 */
#define CGL_EMITTER_DISC_TRIES 4

/* -------------------------------------------------------------------------- */
/* Sine table                                                                 */
/* -------------------------------------------------------------------------- */

/**
 * `sin(i * 90 deg / 64)` in Q8 (256 = 1.0), for `i = 0..64`.
 *
 * Generated, not hand written: `round(256 * sin(i * pi / 128))`. The table is
 * **exactly as fine as the angle type** (0..255 = one turn = 64 units per
 * quadrant), so no interpolation is needed and the value at every representable
 * angle is the correctly rounded one.
 *
 * `int16_t` rather than `uint8_t` because `i == 64` is **256**, which no 8 bit type
 * can hold -- the alternative is a sine that peaks at 255 and a horizontal beam
 * whose speed is 0.4 % low, i.e. an exactness that costs 65 bytes of flash and buys
 * a test that can assert `vx == speed` with no tolerance. Negating 256 still fits
 * (`-256` in an `int16_t`), which is why `cgl_emitter_sin_q8(192)` -- straight up --
 * is exactly `-256` and not `-255`.
 */
const int16_t cgl_emitter__sin_q8[65] = {
       0,   6,  13,  19,  25,  31,  38,  44,
      50,  56,  62,  68,  74,  80,  86,  92,
      98, 104, 109, 115, 121, 126, 132, 137,
     142, 147, 152, 157, 162, 167, 172, 177,
     181, 185, 190, 194, 198, 202, 206, 209,
     213, 216, 220, 223, 226, 229, 231, 234,
     237, 239, 241, 243, 245, 247, 248, 250,
     251, 252, 253, 254, 255, 255, 256, 256,
     256
};

/* -------------------------------------------------------------------------- */
/* Rejected-work counter                                                      */
/* -------------------------------------------------------------------------- */

/** File scope, like `cgl_blur_rejected()` / `cgl_layout_rejected()`: it counts a
    programming mistake, and a mistake is not a property of one emitter instance. */
static uint32_t s_rejected = 0u;

uint32_t cgl_emitter_rejected(void)
{
    return s_rejected;
}

/* -------------------------------------------------------------------------- */
/* Small integer helpers                                                      */
/* -------------------------------------------------------------------------- */

/** xorshift32. No libc `rand()`: it is not reentrant, it costs flash, and this
    engine's determinism is what lets the host test assert on exact positions. */
static inline uint32_t cgl_emitter__rand(cgl_emitter_t *e)
{
    uint32_t x = e->seed;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    e->seed = x;
    return x;
}

/** Uniform-ish value in `lo..hi` (inclusive) from the deterministic stream. */
static inline int32_t cgl_emitter__rand_range(cgl_emitter_t *e, int32_t lo, int32_t hi)
{
    const uint32_t span = (uint32_t)(hi - lo + 1);

    return lo + (int32_t)(cgl_emitter__rand(e) % span);
}

/**
 * `c0` to `c1` by `f/256`, **one RGB565 channel at a time**.
 *
 * The per-channel form is not a style choice. RGB565 puts red, green and blue in
 * one integer with no carry room between the fields, so interpolating the packed
 * value mixes them: the difference `c1 - c0` borrows across the field boundary
 * whenever the low field decreases while the high one increases, and the ramp then
 * passes through colours that are in neither stop -- a white -> blue ramp goes
 * through a green nobody asked for. (It is the same failure as the packed box-blur
 * average documented in `cgl_blur.c`, where the red field's division remainder
 * landed in the green field and the blur *created* ink. An interpolation is a
 * multiply rather than a divide, but the borrow is a borrow.)
 */
CGL_EXT_INLINE uint16_t cgl_emitter__lerp565(uint16_t c0, uint16_t c1, int32_t f)
{
    int32_t r = (int32_t)((c0 >> 11) & 0x1Fu);
    int32_t g = (int32_t)((c0 >> 5) & 0x3Fu);
    int32_t b = (int32_t)(c0 & 0x1Fu);

    r += (((int32_t)((c1 >> 11) & 0x1Fu) - r) * f) / 256;
    g += (((int32_t)((c1 >> 5) & 0x3Fu) - g) * f) / 256;
    b += (((int32_t)(c1 & 0x1Fu) - b) * f) / 256;

    return (uint16_t)((r << 11) | (g << 5) | b);
}

/** Linear `a0..a1` at `f/256`, for the Q8 alpha. */
CGL_EXT_INLINE uint16_t cgl_emitter__lerp_u16(uint16_t a0, uint16_t a1, int32_t f)
{
    return (uint16_t)((int32_t)a0 + ((((int32_t)a1 - (int32_t)a0) * f) / 256));
}

/* -------------------------------------------------------------------------- */
/* The reference preset                                                       */
/* -------------------------------------------------------------------------- */

void cgl_emitter_desc_default(cgl_emitter_desc_t *d)
{
    if (d == NULL)
    {
        return;
    }

    memset(d, 0, sizeof(*d));

    /* The centre of the panel, so that an emitter handed to a painter and stepped
       once shows something: an effect whose default position is off screen is
       indistinguishable from an effect that does not work. */
    d->ox_q4 = CGL_EMITTER_PX(CGL_EMITTER_SCREEN_W / 2);
    d->oy_q4 = CGL_EMITTER_PX(CGL_EMITTER_SCREEN_H / 2);

    d->shape = CGL_EMITTER_SHAPE_POINT;
    d->shape_w_q4 = 0;
    d->shape_h_q4 = 0;

    /* Up the screen, in every direction. 128 units is a half turn either side of
       the centre, so the centre stops mattering and the source is omni-
       directional -- "a spark burst", which is the thing an emitter is most often
       wanted for and the hardest to get wrong. */
    d->dir_a = CGL_EMITTER_UP;
    d->cone_a = 128u;

    d->vmin_q4 = CGL_EMITTER_ONE + (CGL_EMITTER_ONE / 2); /* 1.5 px per step */
    d->vmax_q4 = CGL_EMITTER_PX(4);                       /* 4 px per step   */

    d->life_min = 24u; /* 0.4 s at the reference 16 ms step */
    d->life_max = 48u; /* 0.8 s                              */

    /* Gravity alone: one unit of Q12.4 per step^2 is 1/16 px/step^2, which over a
       48 step life reaches 3 px/step and falls 72 px. A spark falls; it does not
       plummet. Note the value is *small* and the temptation is to make it 16 (one
       whole px per step^2), which is a 1150 px drop over the same life -- the cloud
       leaves the panel in eight frames and the effect reads as "the emitter is
       broken". */
    d->ax_q4 = 0;
    d->ay_q4 = 1;
    d->turb_q4 = 0;

    d->drag_shift = 0u;

    d->rate_q8 = 256u; /* one particle per logical step */

    d->size = 2u;
    d->draw = CGL_EMITTER_DRAW_DOT;

    /* White-hot -> amber -> out. Three stops, because a spark's colour story has
       three chapters (the flash, the glow, the ember) and because the third one is
       where the alpha reaches zero: a ramp whose last stop is still opaque leaves a
       hard-edged dot that pops out of existence rather than fading. */
    d->stop_count = 3u;
    d->stop[0].t = 0u;
    d->stop[0].color = (uint16_t)CGL_EMITTER_RGB565(255, 255, 255);
    d->stop[0].alpha_q8 = 256u;
    d->stop[1].t = 96u;
    d->stop[1].color = (uint16_t)CGL_EMITTER_RGB565(255, 176, 32);
    d->stop[1].alpha_q8 = 256u;
    d->stop[2].t = 255u;
    d->stop[2].color = (uint16_t)CGL_EMITTER_RGB565(128, 32, 0);
    d->stop[2].alpha_q8 = 0u;
}

/* -------------------------------------------------------------------------- */
/* Validation                                                                 */
/* -------------------------------------------------------------------------- */

/**
 * Is this descriptor something the engine can run?
 *
 * Everything rejected here has a "helpful" repair that produces a picture which is
 * subtly not what was asked for, and none of them is visible in a screenshot:
 *
 *      life_max == 0        every particle is born dead: "the emitter does nothing"
 *      life_max < life_min  the lifetime range is empty
 *      vmax < vmin          the speed range is empty
 *      negative vmin        a negative speed is a *direction*, and the direction is
 *                           the cone's job -- silently it is a cone pointing the
 *                           other way for the slow half of the particles
 *      DISC with r < 1      a disc emitter that emits from a point
 *      size outside 1..7    the painter draws 0 px dots, or a "spark" 40 px wide
 *      drag_shift > 15      the drag annihilates the velocity in one step
 *      non-ascending stops  the ramp's colours are in a different order from the
 *                           one the page wrote down
 *
 * So each of them is refused and counted instead, and the emitter keeps the
 * descriptor it had (i.e. the effect does not change at all, which is the only
 * outcome that cannot be mistaken for "the new parameters are working").
 */
static bool cgl_emitter__valid_desc(const cgl_emitter_desc_t *d)
{
    uint8_t i;

    if (d->life_min == 0u)
    {
        return false;
    }
    if ((d->life_max == 0u) || (d->life_max < d->life_min))
    {
        return false;
    }
    if (d->vmax_q4 < d->vmin_q4)
    {
        return false;
    }
    if (d->vmin_q4 < 0)
    {
        return false;
    }
    if (d->shape > CGL_EMITTER_SHAPE_DISC)
    {
        return false;
    }
    if ((d->shape == CGL_EMITTER_SHAPE_RECT) && ((d->shape_w_q4 < 0) || (d->shape_h_q4 < 0)))
    {
        return false;
    }
    if ((d->shape == CGL_EMITTER_SHAPE_DISC) && (d->shape_w_q4 < 1))
    {
        return false;
    }
    if (d->drag_shift > 15u)
    {
        return false;
    }
    if ((d->size < 1u) || (d->size > 7u))
    {
        return false;
    }
    if (d->draw > CGL_EMITTER_DRAW_GLOW)
    {
        return false;
    }
    if (d->flat_alpha_q8 > 256u)
    {
        return false;
    }
    if (d->stop_count > CGL_EMITTER_RAMP_STOPS)
    {
        return false;
    }
    for (i = 0u; i < d->stop_count; i++)
    {
        if (d->stop[i].alpha_q8 > 256u)
        {
            return false;
        }
        if ((i > 0u) && (d->stop[i].t <= d->stop[i - 1u].t))
        {
            /* Strictly ascending: a duplicate `t` is a zero-width segment, which
               would make the interpolation divide by zero. */
            return false;
        }
    }
    return true;
}

/* -------------------------------------------------------------------------- */
/* Lifecycle                                                                  */
/* -------------------------------------------------------------------------- */

cgl_emitter_t *cgl_emitter_init(void *storage, uint32_t storage_bytes)
{
    cgl_emitter_t *e;
    cgl_emitter_desc_t d;

    if ((storage == NULL) || (storage_bytes < CGL_EMITTER_STORAGE_BYTES(CGL_EMITTER_MAX)))
    {
        return NULL;
    }

    e = (cgl_emitter_t *)storage;
    memset(e, 0, sizeof(*e));
    e->seed = 0x9E3779B9u; /* non-zero: xorshift is stuck at 0 */
    e->active = 0u;
    e->max_active = 0u;

    /* A usable emitter out of the box, and *validated* rather than assigned -- so
       the reference preset is held to the same gate as a page's own, and a change
       to the tuning that made it invalid would fail here rather than ship. */
    cgl_emitter_desc_default(&d);
    (void)cgl_emitter_set_desc(e, &d);
    return e;
}

void cgl_emitter_reset(cgl_emitter_t *e)
{
    if (e == NULL)
    {
        return;
    }
    memset(e->particle, 0, sizeof(e->particle));
    e->active = 0u;
    e->max_active = 0u;
    e->acc = 0u;
    /* The counters are deliberately NOT cleared -- see the header. */
}

const cgl_emitter_desc_t *cgl_emitter_get_desc(const cgl_emitter_t *e)
{
    return (e != NULL) ? &e->desc : NULL;
}

bool cgl_emitter_set_desc(cgl_emitter_t *e, const cgl_emitter_desc_t *d)
{
    cgl_emitter_desc_t tmp;

    if (e == NULL)
    {
        return false;
    }
    if (d == NULL)
    {
        cgl_emitter_desc_default(&tmp);
        d = &tmp;
    }

    if (!cgl_emitter__valid_desc(d))
    {
        s_rejected++;
        return false;
    }

    /* The descriptor is copied **except** for the fields that describe the
       instance rather than the effect: nothing here, in fact -- `tag`,
       `collider`, `bounds` and the counters live outside the descriptor on
       purpose, so installing a preset cannot silently rewire where the particles
       collide. That is the whole reason they are not descriptor fields. */
    e->desc = *d;
    return true;
}

void cgl_emitter_set_origin(cgl_emitter_t *e, int32_t x_q4, int32_t y_q4)
{
    if (e == NULL)
    {
        return;
    }
    e->desc.ox_q4 = x_q4;
    e->desc.oy_q4 = y_q4;
}

void cgl_emitter_set_rate(cgl_emitter_t *e, uint16_t per_256_steps)
{
    if (e == NULL)
    {
        return;
    }
    e->desc.rate_q8 = per_256_steps;
}

void cgl_emitter_set_tag(cgl_emitter_t *e, uint8_t tag)
{
    if (e == NULL)
    {
        return;
    }
    e->tag = tag;
}

/* -------------------------------------------------------------------------- */
/* The colour ramp                                                            */
/* -------------------------------------------------------------------------- */

void cgl_emitter_set_color(cgl_emitter_t *e, uint16_t color)
{
    if (e == NULL)
    {
        return;
    }
    e->desc.stop_count = 0u;
    e->desc.flat_color = color;
    e->desc.flat_alpha_q8 = 256u;
}

void cgl_emitter_set_ramp2(cgl_emitter_t *e, uint16_t c0, uint16_t a0,
                           uint16_t c1, uint16_t a1)
{
    if (e == NULL)
    {
        return;
    }
    if ((a0 > 256u) || (a1 > 256u))
    {
        s_rejected++; /* not clamped: see the note on validation above */
        return;
    }
    e->desc.stop_count = 2u;
    e->desc.stop[0].t = 0u;
    e->desc.stop[0].color = c0;
    e->desc.stop[0].alpha_q8 = a0;
    e->desc.stop[1].t = 255u;
    e->desc.stop[1].color = c1;
    e->desc.stop[1].alpha_q8 = a1;
}

bool cgl_emitter_add_stop(cgl_emitter_t *e, uint8_t t, uint16_t color, uint16_t alpha_q8)
{
    uint8_t n;

    if (e == NULL)
    {
        return false;
    }
    if (alpha_q8 > 256u)
    {
        s_rejected++;
        return false;
    }
    n = e->desc.stop_count;
    if (n >= (uint8_t)CGL_EMITTER_RAMP_STOPS)
    {
        s_rejected++;
        return false;
    }
    if ((n > 0u) && (t <= e->desc.stop[n - 1u].t))
    {
        s_rejected++;
        return false;
    }

    e->desc.stop[n].t = t;
    e->desc.stop[n].color = color;
    e->desc.stop[n].alpha_q8 = alpha_q8;
    e->desc.stop_count = (uint8_t)(n + 1u);
    return true;
}

void cgl_emitter_clear_ramp(cgl_emitter_t *e)
{
    if (e == NULL)
    {
        return;
    }
    e->desc.stop_count = 0u;
}

void cgl_emitter_sample(const cgl_emitter_t *e, uint8_t t, uint16_t *color_out, uint16_t *alpha_out)
{
    const cgl_emitter_desc_t *d;
    uint16_t c;
    uint16_t a;

    if (e == NULL)
    {
        if (color_out != NULL)
        {
            *color_out = 0u;
        }
        if (alpha_out != NULL)
        {
            *alpha_out = 0u;
        }
        return;
    }

    d = &e->desc;

    if (d->stop_count == 0u)
    {
        c = d->flat_color;
        a = d->flat_alpha_q8;
    }
    else if (t <= d->stop[0].t)
    {
        c = d->stop[0].color;
        a = d->stop[0].alpha_q8;
    }
    else
    {
        uint8_t i = 1u;

        while ((i < d->stop_count) && (t > d->stop[i].t))
        {
            i++;
        }
        if (i >= d->stop_count)
        {
            /* Past the last stop the last stop **holds**. A ramp that ends at
               t = 200 goes flat for the last fifth of the particle's life, which is
               what "the smoke is grey by now" means; wrapping back to the first
               stop instead would relight every particle just before it died. */
            c = d->stop[d->stop_count - 1u].color;
            a = d->stop[d->stop_count - 1u].alpha_q8;
        }
        else
        {
            const uint8_t t0 = d->stop[i - 1u].t;
            const uint8_t t1 = d->stop[i].t;
            const int32_t f = (((int32_t)t - (int32_t)t0) * 256) / ((int32_t)t1 - (int32_t)t0);

            c = cgl_emitter__lerp565(d->stop[i - 1u].color, d->stop[i].color, f);
            a = cgl_emitter__lerp_u16(d->stop[i - 1u].alpha_q8, d->stop[i].alpha_q8, f);
        }
    }

    if (color_out != NULL)
    {
        *color_out = c;
    }
    if (alpha_out != NULL)
    {
        *alpha_out = a;
    }
}

uint8_t cgl_emitter_progress_q8(const cgl_emitter_particle_t *p)
{
    if (p == NULL)
    {
        return 0u;
    }
    if (p->span <= 1u)
    {
        /* A one-step particle is a flash: it is drawn once, at the birth colour.
           Returning 255 would draw it at the death colour instead, which for the
           reference ramp is fully transparent -- i.e. a one step life would be
           invisible, and "my shortest particles do not appear" is a bug report
           nobody would connect to a division by `span - 1`. */
        return 0u;
    }
    if (p->life >= p->span)
    {
        return 0u;
    }

    /* `life` counts down from `span` at birth to 1 on the last live step, so the
       denominator is `span - 1` and not `span`: it is the denominator that makes
       the *last* live step land exactly on 255. */
    return (uint8_t)(((int32_t)(p->span - p->life) * 255) / (int32_t)(p->span - 1u));
}

void cgl_emitter_particle_look(const cgl_emitter_t *e, const cgl_emitter_particle_t *p,
                               uint16_t *color_out, uint16_t *alpha_out)
{
    cgl_emitter_sample(e, cgl_emitter_progress_q8(p), color_out, alpha_out);
}

/* -------------------------------------------------------------------------- */
/* Collision and culling                                                      */
/* -------------------------------------------------------------------------- */

void cgl_emitter_set_collider(cgl_emitter_t *e, cgl_emitter_box_t box, uint8_t mode,
                              uint16_t restitution_q8)
{
    if (e == NULL)
    {
        return;
    }
    if (mode > CGL_EMITTER_COLLIDER_TRIGGER)
    {
        s_rejected++;
        return;
    }
    e->collider = box;
    e->collide_mode = mode;
    e->restitution_q8 = (restitution_q8 > 256u) ? 256u : restitution_q8;
}

void cgl_emitter_set_collide_cb(cgl_emitter_t *e, cgl_emitter_collide_fn fn, void *ctx)
{
    if (e == NULL)
    {
        return;
    }
    e->collide_fn = fn;
    e->collide_ctx = ctx;
}

void cgl_emitter_clear_collider(cgl_emitter_t *e)
{
    if (e == NULL)
    {
        return;
    }
    e->collide_mode = CGL_EMITTER_COLLIDER_OFF;
    e->collide_fn = NULL;
    e->collide_ctx = NULL;
}

void cgl_emitter_set_bounds(cgl_emitter_t *e, cgl_emitter_box_t box)
{
    if (e == NULL)
    {
        return;
    }
    e->bounds = box;
    e->bounds_on = true;
}

void cgl_emitter_clear_bounds(cgl_emitter_t *e)
{
    if (e == NULL)
    {
        return;
    }
    e->bounds_on = false;
}

/**
 * Push a particle that has just entered the collider back out, and reflect the
 * velocity component across the face it came through.
 *
 * **The face is chosen by the direction of travel, not by proximity.** The obvious
 * rule -- reflect about the nearest face -- is wrong for exactly the case that
 * matters: a particle falling at 6 px/step into a 8 px tall floor plank is nearer
 * the plank's *bottom* face by the time it is inside, so the rule ejects it
 * downwards, and the spark sails through the floor. Restricting the candidates to
 * the faces the particle could actually have entered through (moving right can only
 * have come in the left face, and so on) makes the choice correct at any speed and
 * costs one comparison per axis.
 */
static void cgl_emitter__resolve(cgl_emitter_t *e, cgl_emitter_particle_t *p,
                                 int32_t *nx, int32_t *ny)
{
    const cgl_emitter_box_t *b = &e->collider;
    const int32_t pl = *nx - (int32_t)b->x0;
    const int32_t pr = (int32_t)b->x1 - *nx;
    const int32_t pt = *ny - (int32_t)b->y0;
    const int32_t pb = (int32_t)b->y1 - *ny;
    int32_t best = 0x7FFFFFFF;
    uint8_t axis = 0u; /* 0 = x, 1 = y */
    int32_t out = 0;

    if (p->vx > 0)
    {
        if (pl < best)
        {
            best = pl;
            axis = 0u;
            out = (int32_t)b->x0 - 1;
        }
    }
    else if (p->vx < 0)
    {
        if (pr < best)
        {
            best = pr;
            axis = 0u;
            out = (int32_t)b->x1 + 1;
        }
    }
    if (p->vy > 0)
    {
        if (pt < best)
        {
            best = pt;
            axis = 1u;
            out = (int32_t)b->y0 - 1;
        }
    }
    else if (p->vy < 0)
    {
        if (pb < best)
        {
            best = pb;
            axis = 1u;
            out = (int32_t)b->y1 + 1;
        }
    }

    if (best == 0x7FFFFFFF)
    {
        /* At rest inside the region (or with zero velocity on one axis and an
           entry that gives no candidate at all): there is no direction of travel to
           read the face from, so fall back to the nearest one. This is the only
           path that can pick a face the particle did not come through, and it can
           only be reached when it is not moving -- i.e. when "the nearest face" and
           "the face it came through" are the same statement. */
        if (pl <= pr && pl <= pt && pl <= pb)
        {
            axis = 0u;
            out = (int32_t)b->x0 - 1;
        }
        else if (pr <= pt && pr <= pb)
        {
            axis = 0u;
            out = (int32_t)b->x1 + 1;
        }
        else if (pt <= pb)
        {
            axis = 1u;
            out = (int32_t)b->y0 - 1;
        }
        else
        {
            axis = 1u;
            out = (int32_t)b->y1 + 1;
        }
    }

    if (axis == 0u)
    {
        *nx = out;
        /* The clamp is not decoration: the reflection of -32768 (the one value
           whose negation does not fit an int16_t) would wrap back to itself, and a
           particle stuck at the far edge of the Q12.4 world bouncing in place is a
           worse answer than one pinned at +32767 and culled by the bounds. */
        p->vx = cgl_emitter_clamp_i16(-(((int32_t)p->vx * (int32_t)e->restitution_q8) / 256));
    }
    else
    {
        *ny = out;
        p->vy = cgl_emitter_clamp_i16(-(((int32_t)p->vy * (int32_t)e->restitution_q8) / 256));
    }

    /* Reaching the surface is not the same as stopping: with restitution 128 a
       particle loses half its speed per bounce and "half of 1/16 px per step" is
       never zero, so without this it shivers on the floor for the rest of its life.
       Below the threshold the motion is inside one pixel, so freezing it is not a
       visible event -- it is the removal of one. */
    if (((p->vx < 0 ? -p->vx : p->vx) < CGL_EMITTER_SETTLE_Q4) &&
        ((p->vy < 0 ? -p->vy : p->vy) < CGL_EMITTER_SETTLE_Q4))
    {
        p->vx = 0;
        p->vy = 0;
        p->flags |= (uint8_t)CGL_EMITTER_PF_RESTING;
    }
}

/**
 * Test one particle's new position against the collider.
 *
 * Returns true when the particle must be **reaped** (a `KILL`), false otherwise.
 * `*nx`/`*ny` may be rewritten (a bounce pushes the particle back out).
 */
static bool cgl_emitter__collide(cgl_emitter_t *e, cgl_emitter_particle_t *p,
                                 int32_t *nx, int32_t *ny)
{
    uint8_t action;

    if (e->collide_mode == CGL_EMITTER_COLLIDER_OFF)
    {
        return false;
    }
    if (!cgl_emitter_box_has(&e->collider, *nx, *ny))
    {
        return false;
    }
    if (((p->flags & (uint8_t)CGL_EMITTER_PF_TRIGGERED) != 0u) &&
        (e->collide_mode == CGL_EMITTER_COLLIDER_TRIGGER))
    {
        return false; /* this particle's single report was already made */
    }

    e->collisions++;

    if (e->collide_fn != NULL)
    {
        action = e->collide_fn(e->collide_ctx, p, p->tag);
    }
    else
    {
        /* No decision-maker: a solid region is the engine's own bounce, a trigger
           has nobody to tell and is only counted. */
        action = (e->collide_mode == CGL_EMITTER_COLLIDER_SOLID) ? (uint8_t)CGL_EMITTER_HIT_BOUNCE
                                                                 : (uint8_t)CGL_EMITTER_HIT_IGNORE;
        if (e->collide_mode == CGL_EMITTER_COLLIDER_TRIGGER)
        {
            p->flags |= (uint8_t)CGL_EMITTER_PF_TRIGGERED;
        }
    }

    if (action == (uint8_t)CGL_EMITTER_HIT_KILL)
    {
        return true;
    }
    if (action == (uint8_t)CGL_EMITTER_HIT_STICK)
    {
        p->vx = 0;
        p->vy = 0;
        p->flags |= (uint8_t)CGL_EMITTER_PF_RESTING;
        return false;
    }

    if (e->collide_mode == CGL_EMITTER_COLLIDER_TRIGGER)
    {
        /* A trigger never moves the particle: it may be a wind zone (the callback
           has already rewritten `vx`/`vy` and we keep that) or a sensor. `IGNORE`
           is the one answer that means "ask me again next step", which is what a
           continuous field wants and costs one callback per particle per step
           while it is inside. */
        if (action != (uint8_t)CGL_EMITTER_HIT_IGNORE)
        {
            p->flags |= (uint8_t)CGL_EMITTER_PF_TRIGGERED;
        }
        return false;
    }

    cgl_emitter__resolve(e, p, nx, ny);
    return false;
}

/* -------------------------------------------------------------------------- */
/* Spawning                                                                   */
/* -------------------------------------------------------------------------- */

/**
 * Place one particle at its spawn point, with full life and zero accumulated
 * motion. Shared by the rate and by `cgl_emitter_emit()` so that a burst and a
 * stream can never diverge in feel.
 */
static void cgl_emitter__spawn(cgl_emitter_t *e, cgl_emitter_particle_t *p)
{
    const cgl_emitter_desc_t *d = &e->desc;
    int32_t sx = d->ox_q4;
    int32_t sy = d->oy_q4;
    int32_t a;
    int32_t speed;
    int16_t cs;
    int16_t sn;

    /* --- where --- */
    if (d->shape == CGL_EMITTER_SHAPE_RECT)
    {
        sx += cgl_emitter__rand_range(e, -(int32_t)d->shape_w_q4, (int32_t)d->shape_w_q4);
        sy += cgl_emitter__rand_range(e, -(int32_t)d->shape_h_q4, (int32_t)d->shape_h_q4);
    }
    else if (d->shape == CGL_EMITTER_SHAPE_DISC)
    {
        const int32_t r = (int32_t)d->shape_w_q4;
        const int32_t r2 = r * r;
        int32_t tries = 0;

        while (tries < CGL_EMITTER_DISC_TRIES)
        {
            const int32_t tx = cgl_emitter__rand_range(e, -r, r);
            const int32_t ty = cgl_emitter__rand_range(e, -r, r);

            tries++;
            if (((tx * tx) + (ty * ty)) <= r2)
            {
                sx += tx;
                sy += ty;
                break;
            }
            /* Tries exhausted: fall through with the particle still on the centre,
               which is a legal point of the disc (see CGL_EMITTER_DISC_TRIES). */
        }
    }

    /* --- which way --- */
    if (d->cone_a == 0u)
    {
        a = (int32_t)d->dir_a;
    }
    else
    {
        a = (int32_t)d->dir_a + cgl_emitter__rand_range(e, -(int32_t)d->cone_a, (int32_t)d->cone_a);
    }
    cs = cgl_emitter_cos_q8((uint8_t)a);
    sn = cgl_emitter_sin_q8((uint8_t)a);

    /* --- how fast --- */
    speed = cgl_emitter__rand_range(e, d->vmin_q4, d->vmax_q4);

    p->vx = cgl_emitter_clamp_i16(((int32_t)speed * cs) / 256);
    p->vy = cgl_emitter_clamp_i16(((int32_t)speed * sn) / 256);

    /* --- the per particle acceleration: drawn once, then never touched --- */
    p->ax = cgl_emitter_clamp_i16((int32_t)d->ax_q4 +
                                  ((d->turb_q4 != 0) ? cgl_emitter__rand_range(e, -(int32_t)d->turb_q4, (int32_t)d->turb_q4) : 0));
    p->ay = cgl_emitter_clamp_i16((int32_t)d->ay_q4 +
                                  ((d->turb_q4 != 0) ? cgl_emitter__rand_range(e, -(int32_t)d->turb_q4, (int32_t)d->turb_q4) : 0));

    /* --- when it dies --- */
    p->span = (uint8_t)cgl_emitter__rand_range(e, d->life_min, d->life_max);
    p->life = p->span;

    p->tag = e->tag;
    p->flags = 0u;

    /* The position is clamped rather than rejected: a nozzle outside the Q12.4
       window is a page mistake, and an emitter at the edge of the world is a much
       better answer than a particle whose coordinates wrapped (see the file
       comment). */
    p->x = cgl_emitter_clamp_i16(sx);
    p->y = cgl_emitter_clamp_i16(sy);
}

uint16_t cgl_emitter_emit(cgl_emitter_t *e, uint16_t count)
{
    uint16_t born = 0u;
    uint16_t i;

    if ((e == NULL) || (count == 0u))
    {
        return 0u;
    }

    /* One pass over the pool, filling free slots until `count` is satisfied. Not
       "find a free slot, then find the next one": that would be O(pool) per spawned
       particle, i.e. 16k index steps for a 128 particle pool at one particle a
       step. This is O(pool) for the whole call. */
    for (i = 0u; (i < CGL_EMITTER_MAX) && (born < count); i++)
    {
        cgl_emitter_particle_t *p = &e->particle[i];

        if (p->life != 0u)
        {
            continue;
        }
        cgl_emitter__spawn(e, p);
        born++;
        e->active++;
        if (e->active > e->max_active)
        {
            e->max_active = e->active;
        }
    }

    e->spawned += (uint32_t)born;
    if (born < count)
    {
        /* Counted, not hidden: a full pool means the effect is thinning out, and
           "the fire looks sparse" is much easier to find as a number than as a
           guess about the rate. */
        e->dropped += (uint32_t)(count - born);
    }
    return born;
}

/* -------------------------------------------------------------------------- */
/* One logical step                                                           */
/* -------------------------------------------------------------------------- */

void cgl_emitter_step(cgl_emitter_t *e)
{
    uint16_t i;

    if (e == NULL)
    {
        return;
    }

    /* ---------------------------------------------------------------------
       Pass 1: the particles that already exist.
       --------------------------------------------------------------------- */
    for (i = 0u; i < CGL_EMITTER_MAX; i++)
    {
        cgl_emitter_particle_t *p = &e->particle[i];

        if (p->life == 0u)
        {
            continue;
        }

        if ((p->flags & (uint8_t)CGL_EMITTER_PF_RESTING) == 0u)
        {
            int32_t nx;
            int32_t ny;

            /* Drag, then force, then integrate: semi-implicit Euler, the same order
               `cgl_phys2d` and `cgl_particles` use, so "what a particle does" and
               "what a rigid body does" agree. Doing it the other way round makes the
               first step integrate an undamped velocity and the puff jumps by one
               step's worth of overshoot. */
            if (e->desc.drag_shift > 0u)
            {
                p->vx = (int16_t)(p->vx - (p->vx >> e->desc.drag_shift));
                p->vy = (int16_t)(p->vy - (p->vy >> e->desc.drag_shift));
            }

            p->vx = cgl_emitter_clamp_i16((int32_t)p->vx + p->ax);
            p->vy = cgl_emitter_clamp_i16((int32_t)p->vy + p->ay);

            nx = (int32_t)p->x + p->vx;
            ny = (int32_t)p->y + p->vy;

            /* The arithmetic guard comes first, and it is a guard rather than a
               clamp: what is stored must always be a legal int16 coordinate, or the
               next step starts from a wrapped value and the particle reappears
               mirrored on the other side of the panel. */
            if ((nx < -32768) || (nx > 32767) || (ny < -32768) || (ny > 32767))
            {
                p->life = 0u;
                e->died++;
                if (e->active > 0u)
                {
                    e->active--;
                }
                continue;
            }

            /* The cull box is checked **before** the collider, which is the order
               that matters: a page that culls to the panel and puts the floor just
               below it reaps every spark one step before it lands -- the spark
               falls, vanishes, and nothing says why. See the file comment. */
            if (e->bounds_on && !cgl_emitter_box_has(&e->bounds, nx, ny))
            {
                p->life = 0u;
                e->died++;
                if (e->active > 0u)
                {
                    e->active--;
                }
                continue;
            }

            if (cgl_emitter__collide(e, p, &nx, &ny))
            {
                p->life = 0u;
                e->died++;
                if (e->active > 0u)
                {
                    e->active--;
                }
                continue;
            }

            p->x = cgl_emitter_clamp_i16(nx);
            p->y = cgl_emitter_clamp_i16(ny);
        }

        p->life = (uint8_t)(p->life - 1u);
        if (p->life == 0u)
        {
            e->died++;
            if (e->active > 0u)
            {
                e->active--;
            }
        }
    }

    /* ---------------------------------------------------------------------
       Pass 2: the rate.

       Simulate-then-spawn, and the order is not arbitrary. A particle born this
       step is *placed*, not moved: it sits at the spawn point with full life when
       the frame is drawn, which is the one pixel an emitter has to appear at.
       Integrating it in the same step would move it before it was ever seen. The
       ordering also means a slot freed by a death in pass 1 is available here, so a
       pool that is exactly full runs at exactly the rate instead of dropping every
       other spawn.
       --------------------------------------------------------------------- */
    {
        const uint32_t acc = (uint32_t)e->acc + (uint32_t)e->desc.rate_q8;

        e->acc = (uint16_t)(acc & 0xFFu);
        if ((acc >> 8) > 0u)
        {
            /* At most 257 (a rate of 65535 plus a 255 remainder), which fits the
               uint16_t the burst API takes. */
            (void)cgl_emitter_emit(e, (uint16_t)(acc >> 8));
        }
    }

    e->steps++;
}

/* -------------------------------------------------------------------------- */
/* Readouts                                                                   */
/* -------------------------------------------------------------------------- */

uint16_t cgl_emitter_active(const cgl_emitter_t *e)
{
    return (e != NULL) ? e->active : 0u;
}

uint16_t cgl_emitter_max_active(const cgl_emitter_t *e)
{
    return (e != NULL) ? e->max_active : 0u;
}

uint32_t cgl_emitter_steps(const cgl_emitter_t *e)
{
    return (e != NULL) ? e->steps : 0u;
}

uint32_t cgl_emitter_spawned(const cgl_emitter_t *e)
{
    return (e != NULL) ? e->spawned : 0u;
}

uint32_t cgl_emitter_dropped(const cgl_emitter_t *e)
{
    return (e != NULL) ? e->dropped : 0u;
}

uint32_t cgl_emitter_died(const cgl_emitter_t *e)
{
    return (e != NULL) ? e->died : 0u;
}

uint32_t cgl_emitter_collisions(const cgl_emitter_t *e)
{
    return (e != NULL) ? e->collisions : 0u;
}

int16_t cgl_emitter_pos_q4(const cgl_emitter_t *e, uint16_t i, uint8_t axis)
{
    if ((e == NULL) || (i >= (uint16_t)CGL_EMITTER_MAX) || (e->particle[i].life == 0u))
    {
        return 0;
    }
    return (axis == 0u) ? e->particle[i].x : e->particle[i].y;
}

int16_t cgl_emitter_vel_q4(const cgl_emitter_t *e, uint16_t i, uint8_t axis)
{
    if ((e == NULL) || (i >= (uint16_t)CGL_EMITTER_MAX) || (e->particle[i].life == 0u))
    {
        return 0;
    }
    return (axis == 0u) ? e->particle[i].vx : e->particle[i].vy;
}

uint8_t cgl_emitter_life(const cgl_emitter_t *e, uint16_t i)
{
    if ((e == NULL) || (i >= (uint16_t)CGL_EMITTER_MAX))
    {
        return 0u;
    }
    return e->particle[i].life;
}

uint8_t cgl_emitter_flags(const cgl_emitter_t *e, uint16_t i)
{
    if ((e == NULL) || (i >= (uint16_t)CGL_EMITTER_MAX))
    {
        return 0u;
    }
    return e->particle[i].flags;
}

#endif /* CGL_CFG_EMITTER */
