// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_emitter.h
  * @brief   Programmable screen-space particle emitter: spawn descriptor, rate,
  *          lifetime, colour ramp over life, one collider. Pure integer.
  *
  *  What this file is
  *  -----------------
  *  The other half of the framework's particle story. `cgl_particles` is a
  *  **scene**: 500 particles of one fitted 3D Logo, one burst, an orbiting
  *  perspective camera and a depth sort, tuned until one effect looked right.
  *  This module is an **emitter**: a continuous source of particles described by
  *  a small struct, in screen space, with no camera and no depth -- fire, smoke,
  *  sparks, a press ripple.
  *
  *  Why a second particle module, and not an upgrade of the first
  *  -----------------------------------------------------------
  *  This was a real decision and it is worth recording, because "two particle
  *  systems" is normally a smell. The three things this module adds are
  *
  *      1. a per-particle colour and alpha, driven by the particle's own age;
  *      2. emission **over time** -- a rate, not one burst;
  *      3. a collision: a particle can hit something and be told what to do.
  *
  *  and each of them lands on an invariant of `cgl_particles` that is published
  *  rather than incidental:
  *
  *    - Its particle is **12 bytes** and the header says so three times, with a
  *      `_Static_assert` and a WARNING, because the smash page overlays its
  *      storage with the physics world and sizes that overlay from
  *      `CGL_PARTICLES_STORAGE_BYTES()`. Carrying an age *independent* of the
  *      remaining life -- which a variable lifetime needs -- costs a byte there,
  *      and a byte on 500 particles is a 17 % growth of a buffer that was fitted
  *      with 2.4 KB of BSS to spare.
  *    - Its world is **Q8.8 in a +-120 px window**, chosen deliberately (see the
  *      "resolution matters, reach does not" note) and gated by a compile time
  *      assert against the Logo grid. Screen space needs the opposite: the whole
  *      panel, plus room for particles to leave it.
  *    - It has **no emission at all**: the cloud is built once and a single
  *      `hit` byte releases particles. A rate is a new piece of state that lives
  *      in the emitter, not in the particle, so it could be added -- but the
  *      effect around it is one burst of one Logo, and the moment it grows a rate
  *      it stops being that effect.
  *    - And the collision the plan wants is against **screen things**: a floor
  *      line, a button. Those are not in `cgl_particles`' 3D world at all.
  *
  *  So the two modules stay separate, with different formats, different pools and
  *  one thing in common: the house rules. Integer only, no heap, no static
  *  storage, nothing but the C standard library in the engine half, every silent
  *  failure given a counter, and every non-obvious choice written down where the
  *  next person will be standing when they break it.
  *
  *  The four formats, and why this one is Q12.4
  *  -----------------------------------------
  *      cgl_particles   Q8.8   +-128 px,   1/256 px   sub-pixel camera, tiny scene
  *      cgl_phys2d      Q12.4  +-2048 px,  1/16 px    rigid bodies, large world
  *      cgl_emitter     Q12.4  +-2048 px,  1/16 px    screen space, large world
  *
  *  A particle here has to be able to be off the panel in any direction and still
  *  be a legal coordinate, which rules out Q8.8's +-128 px the same way it ruled
  *  it out for the physics world. Sharing `cgl_phys2d`'s format is not a
  *  coincidence either: it is what lets a page hand a particle position to a
  *  physics body (or the other way round) without a conversion, which is exactly
  *  the "drag a rigid body with your finger and let particles fly off it" case.
  *  The 1/16 px step is invisible: a particle is 1..7 px across and moves a
  *  fraction of a pixel per step.
  *
  *  How a particle is described (the descriptor)
  *  -------------------------------------------
  *  `cgl_emitter_desc_t` is the plan's "lightweight descriptor" and it is
  *  deliberately a **plain struct with no pointers and no state**, so a page can
  *  write
  *
  *      static const cgl_emitter_desc_t s_fire = { ... };
  *      cgl_emitter_set_desc(&em, &s_fire);
  *
  *  and have the whole preset (shape, cone, speeds, lifetimes, acceleration,
  *  turbulence, drag, ramp, draw mode) sit in flash. `cgl_emitter_set_desc()`
  *  validates it and **rejects** an unusable one rather than repairing it --
  *  "the particles all died instantly" is much easier to find as a counter than
  *  as a picture. There is no per-particle cost to any field in it.
  *
  *  What a particle costs
  *  ---------------------
  *      x, y         position, Q12.4                 2 x 2 B
  *      vx, vy       velocity, Q12.4 per step        2 x 2 B
  *      ax, ay       acceleration, Q12.4 per step^2  2 x 2 B
  *      life         steps of life left (0 = free)       1 B
  *      span         steps it was born with              1 B
  *      tag          the emitter's tag                   1 B
  *      flags        RESTING / TRIGGERED                 1 B
  *                                                  = 16 B
  *
  *  Three of those deserve a sentence:
  *
  *  **`span` is what makes the colour ramp free.** The particle's age *is*
  *  `span - life`, so no separate counter is needed, and the ramp's argument is
  *  one division away from the two bytes already there. The alternative -- one
  *  byte of "progress" advanced by a per-particle rate -- quantises the lifetime
  *  to 256/dt steps and needs a second byte anyway for the rate; storing the
  *  lifetime itself is exact and costs the same.
  *
  *  **`ax, ay` is per particle on purpose.** A single gravity in the descriptor
  *  is one 16 bit value and would have been 4 bytes cheaper per particle, but it
  *  is the difference between smoke that rises in a column and smoke that curls:
  *  the per-particle term is drawn once at birth and then never touched, so it
  *  costs no per-step arithmetic at all, only the 4 bytes. `turbulence` in the
  *  descriptor is its magnitude.
  *
  *  **`tag` is not decoration.** A page runs several emitters at once (fire,
  *  smoke, sparks) and a single collision callback serves all of them; without a
  *  tag the callback cannot tell which emitter a particle came from, and the
  *  obvious workaround -- a separate callback per emitter -- means a separate
  *  context per emitter, which is more state than one byte.
  ******************************************************************************
  */
#ifndef CGL_EMITTER_H
#define CGL_EMITTER_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

/* The module's own knobs -- deliberately NOT a framework header. This engine, and
   the host tests that drive it, build with no CytGL header anywhere in the include
   graph; that is what lets the maths be unit tested on its own and reused by a
   consumer that has no UI framework at all. The half that needs the canvas is
   `cgl_emitter_view.h`, and it is a separate file for exactly this reason (see the
   CytGL manual, section 15.1). */
#include <ext/cgl_emitter_config.h>

/* Q12.4 and `CGL_EXT_INLINE`, shared with the physics and isometric layers rather
   than redefined here -- see the note in `cgl_ext_basis.h` on why the format lives
   in a header of its own. */
#include <ext/cgl_ext_basis.h>

/* ========================================================================== */
/* 1. Fixed point                                                             */
/* ========================================================================== */

/** Fractional bits. 4 = Q12.4, one unit = 1/16 px, the module's shared format. */
#define CGL_EMITTER_SHIFT CGL_EXT_Q4_SHIFT
/** One pixel in Q12.4. */
#define CGL_EMITTER_ONE CGL_EXT_Q4_ONE
/** Convert px -> Q12.4 (compile time only; never used on a variable). */
#define CGL_EMITTER_PX(v) ((int32_t)(v) * CGL_EMITTER_ONE)

/** Q12.4 -> px, truncating. Force inlined: the painter calls it twice per particle
    per band, and a call per conversion costs more than the shift. */
CGL_EXT_INLINE int16_t cgl_emitter_px(int16_t q4)
{
    return (int16_t)(q4 >> CGL_EMITTER_SHIFT);
}

/** Clamp an int32 into int16 (the coordinate type). */
CGL_EXT_INLINE int16_t cgl_emitter_clamp_i16(int32_t v)
{
    if (v > 32767)
    {
        return 32767;
    }
    if (v < -32768)
    {
        return -32768;
    }
    return (int16_t)v;
}

/* ========================================================================== */
/* 2. Angles                                                                  */
/* ========================================================================== */

/**
 * One full turn in angle units. `cgl_emitter_dir()` and `cgl_emitter_sin_q8()`
 * take this as a `uint8_t`, so 0..255 = one turn, 64 = 90 deg, and every wrap is
 * free.
 *
 * **The convention is screen space: +x is right, +y is down, and the angle
 * increases clockwise as seen on the panel** (0 = right, 64 = down, 128 = left,
 * 192 = up). That is the only convention that keeps `(cos, sin)` usable as a
 * direction without a sign flip somewhere, and it is worth stating because the
 * two obvious "up" angles in this codebase are 192 here and 0 in
 * `cgl_particles`' yaw -- a page that copies an angle between the two modules
 * gets a direction rotated by a quarter turn, which looks like a plausible
 * direction and is why this paragraph exists.
 */
#define CGL_EMITTER_TURN 256u
/** Up the screen, in angle units: the direction a fire emits. */
#define CGL_EMITTER_UP 192u
/** Down the screen: the direction falling sparks emit (and gravity's direction). */
#define CGL_EMITTER_DOWN 64u

/**
 * Sine of `a`, Q8 in -256..256.
 *
 * `a` is 0..255 = one turn, i.e. 64 steps per quadrant -- and the table has exactly
 * 64 entries per quadrant, so it is **exactly as fine as the angle can be
 * expressed**: there is no interpolation and no rounding step, and 65 entries cover
 * the whole circle.
 *
 * The table is `int16_t` rather than `uint8_t`, which costs 65 extra bytes of flash
 * and is worth it twice over: a Q8 sine reaches **256** at 90 deg, which no 8 bit
 * type can hold, and the four cardinal directions then come out exactly
 * (`sin(64) == 256`, so a beam along an axis has a velocity of exactly its speed and
 * an exactly zero component on the other axis). Clamping the peak to 255 instead is
 * a 0.4 % error nobody could see -- and it costs an exact `vx == speed` that a test
 * can assert with no tolerance at all, which is the point.
 */
extern const int16_t cgl_emitter__sin_q8[65];

static inline int16_t cgl_emitter_sin_q8(uint8_t a)
{
    uint8_t idx = (uint8_t)(a & 0x3Fu);
    int16_t v;

    if ((a & 0x40u) != 0u)
    {
        idx = (uint8_t)(0x40u - idx); /* 2nd quadrant: mirror instead of a second table */
    }
    v = cgl_emitter__sin_q8[idx];
    return ((a & 0x80u) != 0u) ? (int16_t)(-v) : v;
}

/** Cosine, Q8. cos(a) = sin(a + 90 deg), and 90 deg = 64 units. */
static inline int16_t cgl_emitter_cos_q8(uint8_t a)
{
    return cgl_emitter_sin_q8((uint8_t)(a + 0x40u));
}

/* ========================================================================== */
/* 3. Colour                                                                  */
/* ========================================================================== */

/**
 * Pack 8-8-8 into RGB565, the framework's native colour encoding.
 *
 * **This duplicates `CGL_RGB565()` on purpose, and it defers to it whenever the
 * framework header is visible.** The engine half of this module includes no
 * CytGL header, so it cannot name the framework's macro -- but a preset written
 * with a *different* rounding than the framework's would be one bit off per
 * channel, which is invisible until a ramp is next to a solid fill of "the same"
 * colour. Aliasing it when it exists removes even that: including
 * `<cytgl/cgl_types.h>` first and then this header gives the framework's exact
 * arithmetic.
 */
#ifdef CGL_RGB565
#define CGL_EMITTER_RGB565(r, g, b) ((uint16_t)CGL_RGB565(r, g, b))
#else
#define CGL_EMITTER_RGB565(r, g, b)                            \
    ((uint16_t)((((uint16_t)(r) & 0xF8u) << 8) |               \
                (((uint16_t)(g) & 0xFCu) << 3) |               \
                (((uint16_t)(b) & 0xF8u) >> 3)))
#endif

/**
 * One stop of the ramp that a particle walks along as it ages: at age `t` the
 * particle is `color` at `alpha_q8`.
 *
 * `color` is a plain `uint16_t` in RGB565 -- deliberately not `cgl_color_t`.
 * The engine half of this module includes no framework header, and `cgl_color_t`
 * *is* `uint16_t` (see `cgl_types.h`), so the painter passes these straight
 * through with no conversion and no cast. Naming the framework type here would
 * buy nothing and cost the module its standalone build.
 *
 * `alpha_q8` is 0..256 in the framework's own Q8 opacity convention, which is the
 * one `cgl_canvas_set_ink_alpha()` and `cgl_canvas_fill_rect_blend_q8()` speak, so
 * "this particle is 40 % opaque" is the number 102 and not a second scale.
 * 0 is legal and means the particle is invisible -- the end of a fade-out ramp.
 */
typedef struct
{
    uint8_t t;         /**< age, 0 (born) .. 255 (about to die)        */
    uint16_t color;    /**< RGB565                                     */
    uint16_t alpha_q8; /**< 0..256                                     */
} cgl_emitter_stop_t;

_Static_assert(sizeof(cgl_emitter_stop_t) == 6,
               "a ramp stop is 6 bytes (1 + 2 + 2 with no padding at 2 byte alignment): "
               "the array of them is part of every emitter's RAM");

/* ========================================================================== */
/* 4. The spawn descriptor                                                    */
/* ========================================================================== */

/** Emit from a single point: the origin, exactly. */
#define CGL_EMITTER_SHAPE_POINT 0u
/** Emit anywhere in a rectangle centred on the origin (`shape_w`/`shape_h` are
    **half** extents, i.e. the box is `2*w` by `2*h`). What a fire's base wants. */
#define CGL_EMITTER_SHAPE_RECT 1u
/** Emit anywhere in a disc of radius `shape_w` centred on the origin. A burst. */
#define CGL_EMITTER_SHAPE_DISC 2u

/** Painter: one blended pixel per particle. The cheapest. */
#define CGL_EMITTER_DRAW_PIXEL 0u
/** Painter: a `size` x `size` blended square. The default, and what a spark is. */
#define CGL_EMITTER_DRAW_DOT 1u
/** Painter: a soft round glow of radius `size` (`cgl_canvas_disc_soft()`), which
    is what makes an ember read as a volume rather than a dot. Costs a square root
    per particle, so it is for a handful of particles, not for 128 sparks. */
#define CGL_EMITTER_DRAW_GLOW 2u

/**
 * Everything that decides what the emitter produces, and nothing that changes as
 * it runs.
 *
 * Plain data, no pointers: a page can place a preset in flash and hand it over in
 * one call (`cgl_emitter_set_desc()`), which is the whole reason the descriptor is
 * a struct rather than twenty setters. The per-frame quantities a page really does
 * change -- where the emitter is and how fast it is running -- have setters of
 * their own that write into this struct, because those two change every frame and
 * re-loading the whole descriptor to move a nozzle would be absurd.
 *
 * `draw` and `size` are **carried, not interpreted**: the engine never reads them.
 * They are here so that a preset is complete -- "what the fire looks like" is one
 * object, not an object plus two arguments at every call site -- and the painter
 * (`cgl_emitter_view.h`) is the only thing that reads them.
 */
typedef struct
{
    int32_t ox_q4;        /**< spawn origin, Q12.4 screen px                  */
    int32_t oy_q4;        /**< 0 is the top row, +y is down                   */

    uint8_t shape;        /**< CGL_EMITTER_SHAPE_*                            */
    int16_t shape_w_q4;   /**< RECT: half width.  DISC: radius.  PONT: unused */
    int16_t shape_h_q4;   /**< RECT: half height. DISC: unused.  POINT: unused */

    uint8_t dir_a;        /**< centre of the emission cone, 0..255 angle units */
    uint8_t cone_a;       /**< half angle of the cone, 0..255.
                              0 = a beam, 64 = a half plane, 128 = every
                              direction (and the centre stops mattering).       */

    int16_t vmin_q4;      /**< slowest launch speed, Q12.4 px per step        */
    int16_t vmax_q4;      /**< fastest launch speed, Q12.4 px per step        */

    uint8_t life_min;     /**< shortest lifetime, in logical steps (>= 1)     */
    uint8_t life_max;     /**< longest lifetime, in logical steps            */

    uint16_t rate_q8;     /**< emission rate: particles per **256** logical
                              steps. q8 because a rate is naturally fractional
                              (2.5 particles a step is a real thing) and because
                              0..255 particles per step is far more than any pool
                              can absorb. 0 is legal and means "the source is
                              off": the particles already out there keep flying
                              and ageing, which is exactly what "the tap was
                              closed" should look like.                        */

    int16_t ax_q4;        /**< constant acceleration, Q12.4 per step^2        */
    int16_t ay_q4;        /**< (gravity and wind; +y is down)                 */
    int16_t turb_q4;      /**< magnitude of the **per particle** acceleration
                              jitter added to the two above (symmetric). This is
                              what makes smoke curl instead of rising in a rod.  */

    uint8_t drag_shift;   /**< `v -= v >> drag_shift` per step. 0 = no drag.
                              Each unit of shift is a per-step retention of
                              `1 - 2^-n`; 4 (a 6 % loss per step) is a puff that
                              slows visibly, 7 (0.8 %) is one that coasts.       */

    uint8_t size;         /**< painter: dot size, or glow radius, 1..7 px      */
    uint8_t draw;         /**< painter: CGL_EMITTER_DRAW_*                    */

    cgl_emitter_stop_t stop[CGL_EMITTER_RAMP_STOPS]; /**< colour over life  */
    uint8_t stop_count;   /**< 0 = flat `flat_color`/`flat_alpha_q8`          */
    uint16_t flat_color;  /**< used when `stop_count == 0`                    */
    uint16_t flat_alpha_q8; /**< used when `stop_count == 0`, 0..256          */
} cgl_emitter_desc_t;

/**
 * Fill `d` with the reference "spark" preset: a point source at the centre of the
 * panel emitting at 256/256 (one particle per logical step, 60 a second at the
 * reference 16 ms step) in every direction at 1.5..4 px/step, living 0.4..0.8 s,
 * pulled down by gravity, no drag, drawn as 2 px dots and fading white -> amber ->
 * transparent.
 *
 * **Call this before hand-editing a descriptor.** The all-zero struct is *not* a
 * valid preset -- `life_max == 0` and `vmax == 0` are both rejected by
 * `cgl_emitter_set_desc()` -- and a zeroed descriptor that silently emitted
 * nothing would present as "the emitter does not work" with no counter raised.
 * Starting from the reference makes "what did I forget" a diff rather than a
 * guess.
 */
void cgl_emitter_desc_default(cgl_emitter_desc_t *d);

/* ========================================================================== */
/* 5. Particles                                                               */
/* ========================================================================== */

/** A TRIGGER collider already reported this particle (it fires once per particle). */
#define CGL_EMITTER_PF_TRIGGERED 0x01u
/** Settled or stuck: at rest, no longer integrated and no longer tested against the
    collider. It still ages, so a settled spark still fades out. */
#define CGL_EMITTER_PF_RESTING 0x02u

/**
 * One particle. **16 bytes**, and every byte is accounted for -- see the table at
 * the top of this file for why each field is here and what the alternatives cost.
 *
 * `life == 0` means "free slot", the same convention `cgl_particles` uses, so a
 * caller can read the pool directly and the painter can skip dead entries without
 * consulting the array of flags.
 */
typedef struct
{
    int16_t x;     /**< position, Q12.4 screen px                          */
    int16_t y;
    int16_t vx;    /**< velocity, Q12.4 px per logical step                */
    int16_t vy;
    int16_t ax;    /**< acceleration, Q12.4 px per step^2, per particle    */
    int16_t ay;
    uint8_t life;  /**< steps of life left; 0 = free slot                  */
    uint8_t span;  /**< steps it was born with (the ramp's denominator)    */
    uint8_t tag;   /**< the emitter's tag, so one callback can serve many  */
    uint8_t flags; /**< CGL_EMITTER_PF_*                                  */
} cgl_emitter_particle_t;

_Static_assert(sizeof(cgl_emitter_particle_t) == 16,
               "cgl_emitter_particle_t must stay 16 bytes: the field order (positions, then "
               "velocities, then accelerations, then the scalars) is what leaves no padding, "
               "and the pool size in cgl_emitter_config.h is quoted from it");

/* ========================================================================== */
/* 6. Collision                                                               */
/* ========================================================================== */

/** No collider: particles fly until they age out or leave the bounds. The default. */
#define CGL_EMITTER_COLLIDER_OFF 0u
/**
 * The region is **solid**: a particle that enters it is pushed back out. With no
 * callback the engine reflects the velocity about the face it came through, scaled
 * by the collider's restitution, and a bounce slower than the settle threshold
 * parks the particle (see `CGL_EMITTER_PF_RESTING`). With a callback, the callback
 * decides -- "SOLID" then only means "the region is a thing particles hit".
 */
#define CGL_EMITTER_COLLIDER_SOLID 1u
/**
 * The region is a **trigger**: the particle passes through it and the callback is
 * told, once per particle. With no callback the crossing is only counted, which is
 * still useful -- "is my smoke reaching the vent?" is a number.
 */
#define CGL_EMITTER_COLLIDER_TRIGGER 2u

/** Let the particle continue unchanged. */
#define CGL_EMITTER_HIT_IGNORE 0u
/** Reflect (the engine's own resolution; the callback may have rewritten `vx`/`vy`
    first, and then it is those that are reflected). */
#define CGL_EMITTER_HIT_BOUNCE 1u
/** Stop dead, latch `RESTING`, stop testing. */
#define CGL_EMITTER_HIT_STICK 2u
/** Kill it now (the particle does not age out, it is reaped this step). */
#define CGL_EMITTER_HIT_KILL 3u

/**
 * Called when a particle **enters** the collider region, if a callback is set.
 *
 * The particle is passed **by pointer, non-const**: the callback is the only place
 * a page gets to say what a collision *means*, and the useful answers all involve
 * writing the particle (a bounce along the surface normal of a slope, a stick that
 * pins it to the spot it hit, a splash that re-aims it). Return one of
 * `CGL_EMITTER_HIT_*`.
 *
 * `tag` is the emitter's tag (`cgl_emitter_set_tag()`), so one callback can serve
 * a fire, a smoke plume and a fountain at once and still tell them apart.
 *
 * WARNING: it is called from inside `cgl_emitter_step()`, once per particle per
 * collision at most (the region is only tested while the particle is inside it),
 * so it must not be slow: 128 particles is the whole pool and the frame budget is
 * 16 ms.
 */
typedef uint8_t (*cgl_emitter_collide_fn)(void *ctx, cgl_emitter_particle_t *p, uint8_t tag);

/* ========================================================================== */
/* 7. Engine                                                                  */
/* ========================================================================== */

/**
 * An axis-aligned region in **Q12.4 screen pixels**.
 *
 * WARNING: this is **not** `cgl_particles_rect_t`, and the two differ in units as
 * well as in name -- that one is whole pixels, this one is Q12.4, so the same
 * numbers mean sixteen times as far here. The names are different on purpose: a
 * silent unit mix-up between the two would be a region 16x too large or too small,
 * which still "works" and is exactly the class of bug the framework's
 * `cgl_particles_rect_t` / `cgl_rect_t` pair is also kept apart to prevent. The
 * box is **inclusive** on all four sides, like every rectangle in this codebase.
 */
typedef struct
{
    int16_t x0; /**< Q12.4 */
    int16_t y0;
    int16_t x1;
    int16_t y1;
} cgl_emitter_box_t;

/** Build a box from an origin and a size in px. */
static inline cgl_emitter_box_t cgl_emitter_box_wh(int32_t x_px, int32_t y_px, int32_t w_px, int32_t h_px)
{
    cgl_emitter_box_t b;

    b.x0 = cgl_emitter_clamp_i16(CGL_EMITTER_PX(x_px));
    b.y0 = cgl_emitter_clamp_i16(CGL_EMITTER_PX(y_px));
    b.x1 = cgl_emitter_clamp_i16(CGL_EMITTER_PX(x_px + w_px) - 1);
    b.y1 = cgl_emitter_clamp_i16(CGL_EMITTER_PX(y_px + h_px) - 1);
    return b;
}

/** True when the point is inside `b` (inclusive edges). */
CGL_EXT_INLINE bool cgl_emitter_box_has(const cgl_emitter_box_t *b, int32_t x_q4, int32_t y_q4)
{
    return (x_q4 >= (int32_t)b->x0) && (x_q4 <= (int32_t)b->x1) &&
           (y_q4 >= (int32_t)b->y0) && (y_q4 <= (int32_t)b->y1);
}

/**
 * The emitter: the descriptor, the pool, and the state that changes as it runs.
 *
 * The pool is **inside** this struct and the struct is placed on **caller
 * storage** (see `cgl_emitter_storage_t`), rather than the storage being
 * embedded with a compile time size as `cgl_phys2d` does by default and pointed
 * at with a `_USER_STORAGE` build knob. One form, not two: at 2 KB the pool is
 * big enough that a caller may well want to overlay it with something else (the
 * reference application's bullet time page already overlays its particle engine
 * with the smash page's physics world, because the two pages are never live at
 * once), and a second layout behind a macro is a second layout to keep correct.
 */
typedef struct
{
    cgl_emitter_particle_t particle[CGL_EMITTER_MAX]; /**< the pool          */

    cgl_emitter_desc_t desc;   /**< what to emit (see cgl_emitter_set_desc())    */

    uint8_t tag;               /**< written into every particle this emitter
                                    spawns, and echoed to the collision callback
                                    so one callback can serve several emitters */

    uint16_t acc;              /**< spawn accumulator, 0..255                    */

    uint8_t collide_mode;      /**< CGL_EMITTER_COLLIDER_*                       */
    uint16_t restitution_q8;   /**< outgoing/incoming speed on a bounce, 0..256
                                    (256 = perfectly elastic, 0 = dead stop)    */
    cgl_emitter_box_t collider;   /**< the region                              */
    cgl_emitter_collide_fn collide_fn; /**< NULL = the engine's own resolution */
    void *collide_ctx;         /**< passed back to the callback verbatim         */

    cgl_emitter_box_t bounds;  /**< particles outside this die                   */
    bool bounds_on;            /**< false = no cull box at all                   */

    uint32_t seed;             /**< xorshift state: no libc rand, deterministic  */

    uint32_t steps;            /**< **cumulative** logical steps run             */
    uint32_t spawned;          /**< cumulative particles ever born               */
    uint32_t dropped;          /**< cumulative spawns the full pool refused      */
    uint32_t died;             /**< cumulative particles reaped (aged, culled or
                                    killed by a callback)                        */
    uint32_t collisions;       /**< cumulative **entries** into the collider     */
    uint16_t active;           /**< particles alive right now                    */
    uint16_t max_active;       /**< high water mark, for sizing a pool           */
} cgl_emitter_t;

/* -------------------------------------------------------------------------- */
/* Storage: how much a caller has to provide, as one expression                */
/* -------------------------------------------------------------------------- */

/**
 * Bytes a caller has to hand over for `n` particles.
 *
 * **The `n == CGL_EMITTER_MAX` case is defined as exactly `sizeof(cgl_emitter_t)`**
 * and the arithmetic form exists only so that a variant with a run-time pool size
 * can reuse the macro. The two are tied together by the `_Static_assert` below, and
 * that assert is load bearing rather than documentation -- `cgl_particles` shipped
 * once with a flat "+ 16 bytes of headroom" that made its macro **larger** than the
 * struct it described, so every `cgl_particles_init()` failed its size check and
 * the only visible symptom was an effect that showed nothing at all. A storage gate
 * that is stricter than the storage it gates fails closed and silently; the assert
 * is what stops that happening a second time.
 */
#define CGL_EMITTER_STORAGE_BYTES(n) \
    (((n) == CGL_EMITTER_MAX) \
         ? (uint32_t)sizeof(cgl_emitter_t) \
         : ((uint32_t)(n) * (uint32_t)sizeof(cgl_emitter_particle_t) + 96u))

/**
 * Alignment and size of a conforming storage block, as a type.
 *
 * Use this -- or a union with whatever it overlays -- rather than a plain
 * `uint8_t[]`. The engine casts the storage to `cgl_emitter_t`, whose `uint32_t`
 * counters make 4 byte alignment a requirement, and an unaligned cast is undefined
 * behaviour even when the size is right.
 */
typedef union
{
    cgl_emitter_particle_t align_particle;
    uint16_t align_u16;
    uint32_t align_u32;
    void *align_ptr;
    uint8_t bytes[CGL_EMITTER_STORAGE_BYTES(CGL_EMITTER_MAX)];
} cgl_emitter_storage_t;

_Static_assert(sizeof(cgl_emitter_storage_t) >= CGL_EMITTER_STORAGE_BYTES(CGL_EMITTER_MAX),
               "cgl_emitter_storage_t must hold the pool and the descriptor");
_Static_assert(CGL_EMITTER_STORAGE_BYTES(CGL_EMITTER_MAX) == (uint32_t)sizeof(cgl_emitter_t),
               "CGL_EMITTER_STORAGE_BYTES(CGL_EMITTER_MAX) and sizeof(cgl_emitter_t) disagree: "
               "cgl_emitter_init() would reject correctly sized storage");

/* ========================================================================== */
/* 8. API                                                                     */
/* ========================================================================== */

/**
 * Bind an emitter to caller storage and load the reference "spark" descriptor.
 *
 * **Nothing is allocated here** (the module's no-heap rule): the storage is bound
 * once and outlives the emitter.
 *
 * @param storage        at least `CGL_EMITTER_STORAGE_BYTES(CGL_EMITTER_MAX)` bytes,
 *                       aligned for `cgl_emitter_t` (4 B). Use
 *                       `cgl_emitter_storage_t`.
 * @param storage_bytes  how large `storage` really is. A short buffer is
 *                       **refused** (returns NULL) rather than overrun.
 * @return the bound emitter, or NULL when the storage is NULL or too small
 */
cgl_emitter_t *cgl_emitter_init(void *storage, uint32_t storage_bytes);

/** Particles the storage was sized for (always `CGL_EMITTER_MAX` in this build). */
CGL_EXT_INLINE uint16_t cgl_emitter_capacity(const cgl_emitter_t *e)
{
    (void)e;
    return (uint16_t)CGL_EMITTER_MAX;
}

/**
 * Empty the pool and the spawn accumulator, and stop emitting. **Keeps** the
 * descriptor (so a page can re-arm the same fire) and **keeps** the counters (so
 * `cgl_emitter_dropped()` stays monotone across a reset, which is what makes it
 * assertable).
 *
 * WARNING: this is not "restart the effect" unless the page also clears whatever
 * it derives from the counters; `cgl_emitter_steps()` is deliberately *not*
 * reset, because "how long has this emitter been running" is a property of the
 * emitter's life, not of the effect's.
 */
void cgl_emitter_reset(cgl_emitter_t *e);

/**
 * Install a descriptor. Validates it and returns false **without changing
 * anything** when it is unusable, counting the rejection in
 * `cgl_emitter_rejected()`.
 *
 * Rejected, rather than repaired: `life_max == 0` (every particle would be born
 * dead), `life_max < life_min`, `vmax < vmin`, an unknown shape or draw mode, a
 * `DISC` with a radius below 1, a `size` outside 1..7, a `drag_shift` above 15,
 * or a ramp whose stops are not strictly ascending. Each of those has a "helpful"
 * fix that produces a picture which is subtly not what was asked for -- the
 * particles are too short-lived, they all go the same way, the glow is a dot --
 * and none of them is visible in a screenshot. A counter is.
 *
 * @param d  the descriptor to copy, or NULL for the reference preset
 */
bool cgl_emitter_set_desc(cgl_emitter_t *e, const cgl_emitter_desc_t *d);

/** The live descriptor (read-only: use the setters below, so validation is not
    bypassed). Never NULL for a valid emitter. */
const cgl_emitter_desc_t *cgl_emitter_get_desc(const cgl_emitter_t *e);

/**
 * Move the nozzle. The one descriptor field that changes every frame, so it has a
 * setter of its own: re-loading a whole descriptor to move an emitter would copy
 * 100 bytes a frame and require the page to keep a second copy in RAM.
 */
void cgl_emitter_set_origin(cgl_emitter_t *e, int32_t x_q4, int32_t y_q4);

/**
 * Set the emission rate: particles per 256 logical steps. 256 = one a step,
 * 64 = one every four steps, 5120 = 20 a step, 0 = the source is off (the
 * particles already out there keep flying).
 *
 * Writes `desc.rate_q8`, like `cgl_emitter_set_origin()` writes `desc.ox_q4`: the
 * two fields a page animates every frame are the nozzle and the tap, and both
 * belong to the same descriptor a preset fills.
 *
 * The rate is honoured **exactly on average** by a fractional accumulator
 * (`acc += rate; n = acc >> 8`), so a rate of 100 spawns 100 particles every 256
 * steps and not "roughly one every two or three" -- which matters, because a
 * flicker in a fire is the accumulated error being visible.
 */
void cgl_emitter_set_rate(cgl_emitter_t *e, uint16_t per_256_steps);

/** Tag written into every particle this emitter spawns, echoed back to the
    collision callback. */
void cgl_emitter_set_tag(cgl_emitter_t *e, uint8_t tag);

/** Replace the ramp with a single flat colour at full opacity (no fade). */
void cgl_emitter_set_color(cgl_emitter_t *e, uint16_t color);

/**
 * Replace the ramp with the two-stop case, which is what "fade out over life"
 * is: colour and alpha at birth, and colour and alpha at death.
 */
void cgl_emitter_set_ramp2(cgl_emitter_t *e, uint16_t c0, uint16_t a0,
                           uint16_t c1, uint16_t a1);

/**
 * Append a stop. Stops must be appended in **strictly ascending** `t`; an
 * out-of-order or duplicate stop returns false and counts a rejection rather than
 * being sorted into place (a silently reordered ramp is a ramp whose colours are
 * in a different order from the one the page wrote down, which nothing else would
 * catch). Returns false when the ramp is already full.
 */
bool cgl_emitter_add_stop(cgl_emitter_t *e, uint8_t t, uint16_t color, uint16_t alpha_q8);

/** Back to the flat colour. */
void cgl_emitter_clear_ramp(cgl_emitter_t *e);

/**
 * The colour and alpha of a particle at age `t` (0..255), by linear interpolation
 * between the bracketing stops. Beyond the last stop the last stop's value is held
 * -- so a ramp that ends at t = 200 does not wrap, it goes flat for the last fifth
 * of the particle's life, which is what "the smoke is grey by now" looks like.
 *
 * With no stops the flat colour/alpha is returned. Either output pointer may be
 * NULL.
 */
void cgl_emitter_sample(const cgl_emitter_t *e, uint8_t t, uint16_t *color_out, uint16_t *alpha_out);

/**
 * The age of `p`, 0..255, from `life` and `span`.
 *
 * Exact at both ends: a particle one step from death is at 255 (not
 * `255 - 255/span`), because the ramp's end stop is the one value a fade-to-nothing
 * has to actually **reach** -- an alpha that gets to 6 out of 256 is not a fade,
 * and the last stop is the colour the artist chose for the end.
 */
uint8_t cgl_emitter_progress_q8(const cgl_emitter_particle_t *p);

/** Progress + sample in one call: "what should this particle look like". What the
    painter uses, and the shape a custom painter should use too. */
void cgl_emitter_particle_look(const cgl_emitter_t *e, const cgl_emitter_particle_t *p,
                               uint16_t *color_out, uint16_t *alpha_out);

/**
 * Install a collision region.
 *
 * @param box           the region, Q12.4 screen px
 * @param mode          `CGL_EMITTER_COLLIDER_OFF` / `_SOLID` / `_TRIGGER`
 * @param restitution_q8  outgoing/incoming speed on a bounce the engine resolves
 *                      itself, 0..256. 256 is perfectly elastic (a spark on a
 *                      metal floor), 0 is a dead stop (a spark on carpet) and
 *                      parks the particle. Clamped to 0..256, not rejected: the
 *                      scale is self-evident.
 *
 * WARNING: the test is **containment of the new position**, one step at a time --
 * there is no continuous collision detection, so a particle that travels further in
 * one step than the region is thick can pass straight through it. A 4 px floor plank
 * and a 16 px/step spark is exactly that case. Two ways out, both one line: make the
 * region thicker than the fastest particle's per-step travel, or lower `vmax_q4`.
 * (Continuous detection would need a swept test per particle per step, which is the
 * per-step cost of the whole pool for a case a page can always avoid by choosing a
 * sensible speed.)
 */
void cgl_emitter_set_collider(cgl_emitter_t *e, cgl_emitter_box_t box, uint8_t mode,
                              uint16_t restitution_q8);

/** Give the collider a decision-maker. `ctx` is passed through verbatim and may be
    NULL; `fn` may be NULL to go back to the engine's own resolution. */
void cgl_emitter_set_collide_cb(cgl_emitter_t *e, cgl_emitter_collide_fn fn, void *ctx);

/** Remove the collider entirely (equivalent to `_COLLIDER_OFF` with a NULL box). */
void cgl_emitter_clear_collider(cgl_emitter_t *e);

/**
 * Kill particles that leave this box. This is what keeps an emitter affordable
 * once it runs forever: a particle that has left the panel still costs a spawn
 * slot and a step every frame until it ages out.
 *
 * It is **not** set by default, and that is deliberate: a wrong cull box is a
 * particle that vanishes mid-flight for no visible reason, so it is opt-in, one
 * call, and it counts what it kills (`cgl_emitter_died()`).
 */
void cgl_emitter_set_bounds(cgl_emitter_t *e, cgl_emitter_box_t box);

/** No cull box (the default). */
void cgl_emitter_clear_bounds(cgl_emitter_t *e);

/**
 * Spawn up to `count` particles right now, at their spawn positions with zero
 * velocity and full life. Returns how many were actually born.
 *
 * This is the explicit form next to the rate, and the two are not redundant: a
 * rate is a source, this is an **event** ("the button was pressed, throw twelve
 * particles at the finger"). A burst's particles are placed, not integrated, so
 * the frame that draws them draws them exactly at the burst point -- integrating
 * them in the same step would move them before they were ever seen, which is the
 * one pixel where a ripple has to start.
 */
uint16_t cgl_emitter_emit(cgl_emitter_t *e, uint16_t count);

/**
 * One **logical** simulation step: spawn from the rate, age, integrate, collide,
 * reap.
 *
 * Like `cgl_particles_step()`, it is unitary on purpose: it does not know what a
 * millisecond is. The page owns the time scale and calls it 0..N times per fixed
 * step, which is how "slow motion" is expressed in integers. A page that wants its
 * emitter to run at half speed calls it on alternate frames; nothing inside needs
 * to know.
 *
 * Order, and why it is that order:
 *
 *   1. **simulate** the particles that already exist (drag, acceleration, move,
 *      collide, age, reap);
 *   2. **spawn** the new ones from the rate accumulator.
 *
 * Simulate-then-spawn, so a particle born this step sits at its spawn point with
 * full life when the frame is drawn, and the slot a particle freed by dying in
 * step 1 is available to the rate in step 2 -- i.e. a pool that is exactly full
 * runs at exactly the rate rather than dropping every other spawn.
 */
void cgl_emitter_step(cgl_emitter_t *e);

/* --- readouts ------------------------------------------------------------ */

/** Particles alive right now. */
uint16_t cgl_emitter_active(const cgl_emitter_t *e);

/** High water mark of `cgl_emitter_active()`, for sizing the pool. */
uint16_t cgl_emitter_max_active(const cgl_emitter_t *e);

/** Cumulative logical steps run. */
uint32_t cgl_emitter_steps(const cgl_emitter_t *e);

/** Cumulative particles ever born. */
uint32_t cgl_emitter_spawned(const cgl_emitter_t *e);

/** Cumulative spawns a full pool refused. Non-zero means the pool is too small for
    the rate, and the effect is thinning out without anything else saying so. */
uint32_t cgl_emitter_dropped(const cgl_emitter_t *e);

/** Cumulative particles reaped: aged out, culled by the bounds, or killed by a
    callback. */
uint32_t cgl_emitter_died(const cgl_emitter_t *e);

/** Cumulative **entries** into the collider region (one per particle per entry, not
    one per step). */
uint32_t cgl_emitter_collisions(const cgl_emitter_t *e);

/** File-scope counter: descriptor sets and ramp stops refused as unusable. Normally
    0 in a page that has no bugs; a test asserts on it, and so should a debug build. */
uint32_t cgl_emitter_rejected(void);

/* --- accessors (so a test need not know the layout) ---------------------- */

/** Position component `axis` (0 = x, 1 = y) of particle `i`, Q12.4; 0 for a free
    slot or an out of range index. */
int16_t cgl_emitter_pos_q4(const cgl_emitter_t *e, uint16_t i, uint8_t axis);

/** Velocity component `axis` of particle `i`, Q12.4 per step. */
int16_t cgl_emitter_vel_q4(const cgl_emitter_t *e, uint16_t i, uint8_t axis);

/** Steps of life left, 0 for a free slot. */
uint8_t cgl_emitter_life(const cgl_emitter_t *e, uint16_t i);

/** `CGL_EMITTER_PF_*` of particle `i`. */
uint8_t cgl_emitter_flags(const cgl_emitter_t *e, uint16_t i);

#endif /* CGL_EMITTER_H */
