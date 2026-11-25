// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_phys2d.h
  * @brief   Minimal fixed point 2D circle physics world.
  *
  *  Small engine sized for a 32 KB MCU. The dot matrix logo animation only
  *  needs a very narrow slice of a general physics engine, so this module
  *  implements exactly that slice instead of pulling in a full library (whose
  *  per body / per shape bookkeeping alone would not fit in RAM):
  *
  *    - circular shapes,
  *    - infinite moment of inertia (bodies never rotate),
  *    - identical mass for the dots and one infinitely heavy "wrecking ball",
  *    - zero gravity and zero friction, zero restitution.
  *
  *  That reduces to pure translational circle dynamics, which is what this
  *  module implements: uniform grid broad phase, circle/circle narrow phase
  *  with inelastic impulses, and infinitely heavy kinematic bodies.
  *
  *  Everything is Q12.4 fixed point (1 unit = 1/16 pixel) so the inner loops
  *  are integer only - no libm, no floating point context save.
  *
  *  2.5D vertical axis (z)
  *  ---------------------
  *  Each body also carries a height `z` and a vertical velocity `vz`. They are
  *  integrated with gravity and land on the plane z = 0, but they **never take
  *  part in collision**: the solver stays a pure 2D circle solver in the XY
  *  plane. Two reasons:
  *
  *    - correctness of the metaphor: XY is a *floor*, so debris flying overhead
  *      still knocks into whatever it passes over. A full 3D solver would make
  *      the wrecking ball miss dots it visually ploughs through.
  *    - cost: the broad phase grid, the impulse solve and their tuning all stay
  *      exactly as they are, so the smash behaviour is unchanged and testable.
  *
  *  The vertical axis is what makes the particles read as 3D: cgl_iso2d.h projects
  *  it into the screen y, and debris that skips across the floor is produced by
  *  the launch rule at the end of cgl_phys2d_step() (plane speed > a threshold ->
  *  it takes off, falls back, bounces, takes off again while it is still fast).
  ******************************************************************************
  */
#ifndef CGL_PHYS2D_H
#define CGL_PHYS2D_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h> /* NULL (cgl_phys2d_spring_at() reports an empty slot with it) */

/**
 * Every tunable that depends on the panel size, the memory budget or the feel of
 * the simulation lives in `cgl_phys2d_config.h`, as an overridable `#ifndef` default
 * (see the header of that file). What is left here is only what is genuinely
 * **structural**: the fixed point format, the body flags and the derived
 * geometry.
 */
#include <ext/cgl_phys2d_config.h>
#include <ext/cgl_ext_basis.h>

/* The fixed point format itself is the module's, not this layer's: it lives in
   `cgl_ext_basis.h` because `cgl_iso2d` speaks the same Q12.4 and must be able to use it
   without including anything named after the physics layer. These two are the
   historical spelling of it, kept because the application and the tests are
   written in terms of `CGL_PHYS2D_ONE` ("one pixel, in the module's fixed point"). */
#define CGL_PHYS2D_SHIFT CGL_EXT_Q4_SHIFT /**< fixed point fraction bits (1/16 px)    */
#define CGL_PHYS2D_ONE CGL_EXT_Q4_ONE

/** Body never receives impulses (infinite mass), but still moves. */
#define CGL_PHYS2D_FLAG_KINEMATIC 0x0001u
/** Body takes part in the simulation. */
#define CGL_PHYS2D_FLAG_ACTIVE 0x0002u
/**
 * Render this body as a lit sphere with a ground shadow instead of a flat dot.
 *
 * Set on the wrecking balls. The renderer cannot tell a ball from a dot by
 * geometry alone (both are circles) and this keeps that decision in the data
 * rather than in a radius comparison.
 */
#define CGL_PHYS2D_FLAG_SPHERE 0x0004u

/* The magnitude knobs of the vertical (2.5D) axis -- gravity, launch gain,
   landing restitution, velocity ceiling -- are `CGL_PHYS2D_*` macros in
   `cgl_phys2d_config.h`; the derivation of each is written there, next to the value,
   so that "why 384 and not 256" can never drift away from the number. */

/* -------------------------------------------------------------------------- */
/* Derived geometry -- do not override these directly, override the knobs in   */
/* cgl_phys2d_config.h instead (they are all simple functions of those).           */
/* -------------------------------------------------------------------------- */

/* `CGL_PHYS2D_WORLD_X0/Y0/W/H` come from cgl_phys2d_config.h. At the reference geometry
   (320x172 panel, domain origin -40, size 400 x 256) that is exactly the
   documented world x -40..360, y -40..216. All four are plain literal copies of
   the knobs -- do not "simplify" the origin into a centred derivation, see the
   WARNING in cgl_phys2d_config.h. */

#define CGL_PHYS2D_GRID_W (CGL_PHYS2D_WORLD_W >> CGL_PHYS2D_CELL_SHIFT)
#define CGL_PHYS2D_GRID_H (CGL_PHYS2D_WORLD_H >> CGL_PHYS2D_CELL_SHIFT)
#define CGL_PHYS2D_GRID_CELLS (CGL_PHYS2D_GRID_W * CGL_PHYS2D_GRID_H)

/* -------------------------------------------------------------------------- */
/* Consistency gates                                                          */
/*                                                                            */
/* Not decoration. The reference geometry is the contract: the physics tuning   */
/* in `cgl_phys2d.c` (the 5-neighbour broad phase scan, the "only neighbours are    */
/* ever offered" assumption in `cgl_phys2d__resolve`) was measured against a 50x32  */
/* grid on a 400x256 world. A macro that silently changes the grid does not     */
/* fail loudly -- it makes collisions stop happening, and the only symptom is   */
/* "the ball flies straight through the dot matrix". That is exactly what       */
/* happened once while this file was being parameterised, so the invariant is   */
/* asserted here rather than described in a comment.                            */
/* -------------------------------------------------------------------------- */

/* `CGL_PHYS2D_CELL_SHIFT` is the tunable and `CGL_PHYS2D_CELL_PX` is derived from it, so
   what needs guarding is the range, not a round trip: a shift outside 0..8 either
   collapses the grid or makes one cell larger than the whole domain. The reference
   value (8 px = shift 7) is pinned separately below, because the broad phase scan
   and the contact tuning in `cgl_phys2d.c` were measured against it. */
_Static_assert(CGL_PHYS2D_CELL_SHIFT >= 0 && CGL_PHYS2D_CELL_SHIFT <= 8,
               "CGL_PHYS2D_CELL_SHIFT must be 0..8 (one grid cell of 1..256 px)");

/* The pool is indexed by `int16_t` (`next[]`, and the index `cgl_phys2d_add()`
   returns) and counted by `uint16_t`, so it is the *index type* that decides the
   bound: 32767, not 65535. The looser counter bound would let a pool through that
   wraps to a negative chain link -- a broad phase list that walks out of the pool.
   With caller storage the equivalent bound is checked at run time by
   `cgl_phys2d_init_storage()`, because the capacity is not a compile time constant
   there. */
_Static_assert(CGL_PHYS2D_MAX_BODIES > 0 && CGL_PHYS2D_MAX_BODIES <= 32767,
               "CGL_PHYS2D_MAX_BODIES must be 1..32767: the pool indices are int16_t");

/* The Q12.4 world coordinates live in int16_t, so the domain must fit -- signed. */
_Static_assert((CGL_PHYS2D_WORLD_X0 + CGL_PHYS2D_WORLD_W) <= 32767,
               "the simulation domain does not fit int16_t Q12.4 coordinates: lower CGL_PHYS2D_WORLD_W_PX / CGL_PHYS2D_WORLD_X0_PX");
_Static_assert((CGL_PHYS2D_WORLD_Y0 + CGL_PHYS2D_WORLD_H) <= 32767,
               "the simulation domain does not fit int16_t Q12.4 coordinates: lower CGL_PHYS2D_WORLD_H_PX / CGL_PHYS2D_WORLD_Y0_PX");

_Static_assert(CGL_PHYS2D_GRID_W > 0, "CGL_PHYS2D_CELL_SHIFT is larger than the simulation domain");
_Static_assert(CGL_PHYS2D_GRID_H > 0, "CGL_PHYS2D_CELL_SHIFT is larger than the simulation domain");

/* The reference geometry, pinned. If a panel retarget or a knob change moves any
   of these, the physics tuning has to be revisited as well -- so the build stops
   here and says so, instead of losing collisions at runtime. Overriding the world
   size on purpose therefore means re-deriving these gates too, which is the
   point: the change has to be conscious. */
_Static_assert(CGL_PHYS2D_CELL_Q4 == (8 * CGL_PHYS2D_ONE),
               "the reference geometry uses 8 px broad phase cells; change this gate together with the physics tuning");
_Static_assert(CGL_PHYS2D_WORLD_W == (400 * CGL_PHYS2D_ONE),
               "the reference world is 400 px wide; retuning the physics is required for another width");
_Static_assert(CGL_PHYS2D_WORLD_H == (256 * CGL_PHYS2D_ONE),
               "the reference world is 256 px high; retuning the physics is required for another height");
_Static_assert(CGL_PHYS2D_GRID_W == 50, "the reference broad phase grid is 50 x 32 cells");
_Static_assert(CGL_PHYS2D_GRID_H == 32, "the reference broad phase grid is 50 x 32 cells");

typedef struct
{
    int16_t x;     /**< position, Q12.4                                      */
    int16_t y;     /**< position, Q12.4                                      */
    int16_t vx;    /**< velocity, Q12.4 per step                             */
    int16_t vy;    /**< velocity, Q12.4 per step                             */
    int16_t r;     /**< collision radius, Q12.4                              */
    int16_t z;     /**< height above the floor plane, Q12.4 (2.5D, never <0) */
    int16_t vz;    /**< vertical velocity, Q12.4 per step                    */
    uint16_t flags;
} cgl_phys2d_body_t;

/* -------------------------------------------------------------------------- */
/* Soft constraints (springs)                                                 */
/*                                                                            */
/* A spring is deliberately **not** a body flag and **not** part of the body    */
/* record. It is a *pair*, and the world already has the two things a pair      */
/* needs: a pool with stable indices and a positional correction that knows what */
/* a kinematic body is. What it does not have is a list of pairs -- so that is  */
/* all this adds.                                                              */
/*                                                                            */
/* Two kinds, selected by `flags`, because they are two different *algorithms*  */
/* and not two tunings of one:                                                */
/*                                                                            */
/*   soft  (default)   an explicit force:     v += k * (d - rest)               */
/*                     integrated by the step like every other velocity          */
/*   rigid (RIGID)     a positional projection: the two bodies are moved apart   */
/*                     (or together) until d == rest, weighted by inverse mass.  */
/*                     Not a stiff spring -- no force, no velocity, no ringing.  */
/*                                                                            */
/* The rigid kind exists because a stiff *soft* spring is not a link: the        */
/* explicit integrator is only stable for `k_q8 < 1024` (see the derivation in   */
/* cgl_phys2d.c), so "immovable" cannot be reached by turning the stiffness up,  */
/* only by solving the position instead. It is what makes a two-body dumbbell --  */
/* the closest thing this circle-only world can offer to a capsule -- hold its    */
/* length exactly.                                                              */
/* -------------------------------------------------------------------------- */

/** Slot `a < 0` is free. Nothing else marks a spring as unused. */
typedef struct
{
    int16_t a;      /**< first body index, `0 .. count-1`, or < 0 = free slot  */
    int16_t b;      /**< second body index                                    */
    int16_t rest;   /**< rest length, Q12.4; must be >= 0                     */
    uint16_t k_q8;  /**< soft stiffness, Q8 per step: 256 = 1.0. 0 = inert    */
    uint8_t damp_q8;/**< soft damping, Q8: fraction of the relative normal
                         speed removed per step. 0 = a spring that rings forever,
                         255 = 99.6 % removed, i.e. visibly dead in one step      */
    uint8_t flags;  /**< `CGL_PHYS2D_SPRING_*`                                 */
} cgl_phys2d_spring_t;

/**
 * Solve this spring **positionally** instead of applying a force.
 *
 * With this set, `k_q8` and `damp_q8` are not read at all: the constraint is
 * either satisfied or it is not, and one relaxation pass makes it satisfied. Set
 * it when the two bodies must not drift apart (a link, a dumbbell), clear it when
 * they should be pulled (a suspension, a drag-to-pointer spring).
 */
#define CGL_PHYS2D_SPRING_RIGID 0x01u

/* -------------------------------------------------------------------------- */
/* Static capsules (barriers)                                                 */
/*                                                                            */
/* A capsule is the shape a thick line traces: every point within `r` of the    */
/* segment P0..P1. It is the circle world's answer to a "capsule body", and it   */
/* is deliberately **not** a body, for two reasons that are both structural:     */
/*                                                                            */
/*   - it would need a rotation it cannot have. A body here has infinite moment  */
/*     of inertia (see the file header), so a dynamic capsule struck off centre  */
/*     would have no angular response to give.                                   */
/*   - it cannot go into the broad phase grid. A body is inserted at its         */
/*     **centre**, which is exactly one cell; a segment covers many, and the     */
/*     5-neighbour forward scan that makes every circle pair come up exactly     */
/*     once has no way to express "these two share two cells" (which would       */
/*     resolve the pair twice). The counter to that is not a bigger scan but     */
/*     *not putting it in the grid at all* -- barriers are few, so the pass is   */
/*     a plain loop over the bodies behind an exact AABB reject. `CGL_PHYS2D_    */
/*     MAX_CAPSULES` is therefore "the walls of a level", not a budget to grow.  */
/*                                                                            */
/* What that choice buys, and it is the good kind of consequence: a circle/      */
/* capsule pair can be offered **exactly once** per step with no dedup           */
/* bookkeeping at all -- and neither the grid, its tuning, nor the               */
/* `_Static_assert` reference-geometry gates above have to change by one byte.   */
/* -------------------------------------------------------------------------- */

/** Slot `r < 0` is free. Nothing else marks a capsule as unused. */
typedef struct
{
    int16_t x0; /**< segment end P0, Q12.4                                     */
    int16_t y0; /**< segment end P0, Q12.4                                     */
    int16_t x1; /**< segment end P1, Q12.4; `P1 == P0` is a circle of radius `r`*/
    int16_t y1; /**< segment end P1, Q12.4                                     */
    int16_t r;  /**< capsule radius, Q12.4; **negative = free slot**           */
} cgl_phys2d_capsule_t;

/**
 * Bounds a capsule has to satisfy, and they are not cosmetic: the narrow phase
 * squares a coordinate difference and a radius sum, so a capsule at the far end of
 * the `int16_t` range would overflow the `int32_t` products the contact test is
 * written in. Keeping both ends inside +-2^14 Q12.4 (+-1024 px, where the world is
 * 400 x 256) bounds `dx*dx + dy*dy` by `2 * 2^28`, and the radius sum by
 * `2^12 + a body radius` -- both far below the int32 ceiling. A capsule outside
 * that box is refused and counted rather than silently wrapped, and it is not a
 * case worth being generous about: the world only ever looks at +-40 px around the
 * panel, so every point of a capsule outside this box could not touch anything.
 */
#define CGL_PHYS2D_CAPSULE_LIMIT_Q4 ((int16_t)(1 << 14))
/** Largest capsule radius, Q12.4 (256 px). Bounds the squared radius sum above. */
#define CGL_PHYS2D_CAPSULE_MAX_R_Q4 ((int16_t)(1 << 12))

/* The pool index and live count are the same `int16_t`/`uint16_t` pair as the
   spring pool, so 32767 is the binding bound for the same reason. */
_Static_assert(CGL_PHYS2D_MAX_CAPSULES >= 0 && CGL_PHYS2D_MAX_CAPSULES <= 32767,
               "CGL_PHYS2D_MAX_CAPSULES must be 0..32767 (0 = the barrier pass is compiled out)");

/* The published cost per capsule. Five `int16_t` and no padding anywhere this
   module is built; if a future field moves that, the number in the manual's cost
   table has to move with it, so it is checked rather than described. */
_Static_assert(sizeof(cgl_phys2d_capsule_t) == 10u,
               "cgl_phys2d_capsule_t is five int16_t: the published cost is 10 B per capsule");

/* -------------------------------------------------------------------------- */
/* Time scale                                                                 */
/* -------------------------------------------------------------------------- */

/**
 * Real time, Q8: the world advances by exactly one step per frame.
 *
 * The two entry points have different jobs and it is worth reading this twice:
 *
 *     cgl_phys2d_step(w)               one simulation **sub-step**. Ignores the
 *                                      time scale. This is the call a caller that
 *                                      stands between its own per-step work
 *                                      (gravity, walls -- see cgl_bounce.h) has to
 *                                      wrap, and it is what `world.step` counts.
 *     cgl_phys2d_advance(w)            one **frame** of scaled time: it feeds the
 *                                      accumulator and runs zero or one sub-steps.
 *
 * With the default scale the two are indistinguishable (one frame = one step), and
 * that is the property the test suite pins byte for byte. They are two functions
 * rather than one because "one call = one integration" is the contract the rest of
 * the module is built on (`cgl_bounce_pre_step()` / `cgl_phys2d_step()` /
 * `cgl_bounce_post_step()`, and cgl_debris, both documented around it): a gravity
 * step applied per frame while the integrator runs per two frames is not "half
 * speed", it is gravity applied twice per unit of world time. A caller that wants
 * scaled time replaces `step` with `advance`; a caller that owns its own clock
 * keeps `step` and never learns this function exists.
 *
 * Why the scale lives in this module at all, rather than in `cgl_clock`: this
 * module is standalone and framework-free (`cgl_phys2d.c` includes `<stdint.h>`,
 * `<stdbool.h>` and nothing else, and its job is to be usable with no toolkit at
 * all -- see `cgl_ext_basis.h`). A world has its own clock for the same reason it
 * has its own coordinate system. `cgl_clock` remains the place for *the frame's*
 * fixed-step scheduling; this is the place for *this world's* time.
 */
#define CGL_PHYS2D_TIME_ONE 256u

/**
 * Sizing of the world, for the reference geometry (320x172 panel, 40 px margin,
 * 8 px cells, CGL_PHYS2D_MAX_BODIES = 528). Every entry is a product of the knobs in
 * `cgl_phys2d_config.h`; change a knob there and recompute with this table rather
 * than editing the numbers here.
 *
 *   528  * 16 B (bodies)    =  8448 B
 *   528  *  2 B (grid next) =  1056 B
 *   1600 *  2 B (cell head) =  3200 B        (50 x 32 cells)
 *                    total  ~ 12.4 KB  (was ~14.7 KB before the pool was trimmed)
 *
 * `CGL_PHYS2D_MAX_BODIES` and `CGL_PHYS2D_CELL_PX` themselves are documented in
 * `cgl_phys2d_config.h` -- that is also where the "do not trim the pool below ~500"
 * warning lives, because it is a property of the knob, not of this struct.
 *
 * Where the storage lives
 * ----------------------
 * By default it is **inside the struct**, as above, and the pool size is the
 * compile time `CGL_PHYS2D_MAX_BODIES`. A consumer that would rather place the
 * storage itself -- and choose the pool size at run time -- builds with
 * `-DCGL_PHYS2D_USER_STORAGE=1`; `cgl_phys2d_t` then holds pointers instead of the three
 * arrays and is bound to caller memory with `cgl_phys2d_init_storage()`. The two
 * forms are a compile time choice, because a world must have exactly one layout:
 * a translation unit that sees a *different* `CGL_PHYS2D_USER_STORAGE` value than the
 * one that owns the world would read the struct wrongly. It is a build-wide knob,
 * like `CGL_PHYS2D_MAX_BODIES`.
 */

#ifndef CGL_PHYS2D_USER_STORAGE
#define CGL_PHYS2D_USER_STORAGE 0
#endif

#if CGL_PHYS2D_USER_STORAGE
/**
 * The world on **caller-provided storage**: the pool size is chosen at run time.
 *
 * Nothing is allocated here -- no heap, now or ever (see the module's non-goals).
 * The caller declares the arrays (statically or on its own stack) and hands them
 * over once. `cgl_phys2d_capacity()` reports the resulting pool size and every
 * function works exactly as in the embedded form.
 */
typedef struct
{
    cgl_phys2d_body_t *body;   /**< `capacity` entries -- body pool                */
    int16_t *next;         /**< `capacity` entries -- broad phase chain links  */
    int16_t *cell_head;    /**< `CGL_PHYS2D_GRID_CELLS` entries -- one per cell    */
    uint16_t capacity;     /**< bodies the storage can hold, 1..32767          */
} cgl_phys2d_storage_t;

/**
 * Bytes a caller has to provide for `cap` bodies, **as one expression** so that
 * the three element counts and their sizes can never be guessed wrong:
 *
 *     static struct {
 *         cgl_phys2d_body_t body[CAP];
 *         int16_t       next[CAP];
 *         int16_t       cell_head[CGL_PHYS2D_GRID_CELLS];
 *     } s_store;
 *     _Static_assert(sizeof(s_store) == CGL_PHYS2D_STORAGE_BYTES(CAP), "...");
 *
 * The three parts ("body" x 16 B, "next" x 2 B, "cell_head" x 2 B) are exactly
 * the table at the top of the `cgl_phys2d_t` comment. The caller is free to split
 * them across three separate arrays instead; what it may not do is give fewer
 * entries than it declares as `capacity`, or fewer than `CGL_PHYS2D_GRID_CELLS`
 * cells.
 */
#define CGL_PHYS2D_STORAGE_BYTES(cap) \
    ((uint32_t)(cap) * (uint32_t)sizeof(cgl_phys2d_body_t) + \
     (uint32_t)(cap) * (uint32_t)sizeof(int16_t) + \
     (uint32_t)CGL_PHYS2D_GRID_CELLS * (uint32_t)sizeof(int16_t))

#endif /* CGL_PHYS2D_USER_STORAGE */

typedef struct
{
#if CGL_PHYS2D_USER_STORAGE
    cgl_phys2d_body_t *body;     /**< caller storage, `capacity` entries            */
    int16_t *next;           /**< caller storage, `capacity` entries            */
    int16_t *cell_head;      /**< caller storage, CGL_PHYS2D_GRID_CELLS entries     */
    uint16_t capacity;       /**< pool size, chosen by the caller               */
#else
    cgl_phys2d_body_t body[CGL_PHYS2D_MAX_BODIES];
    int16_t next[CGL_PHYS2D_MAX_BODIES];
    int16_t cell_head[CGL_PHYS2D_GRID_CELLS];
#endif
    uint16_t count;  /**< bodies ever added, 0..cgl_phys2d_capacity(w)          */
    uint16_t active; /**< bodies still inside the simulation domain         */
    uint16_t active_dynamic; /**< active bodies that are not kinematic      */
    uint32_t step;   /**< simulation **sub-steps** actually run (the depth sort's
                          identity of the position set -- so it counts what moved,
                          not how many times the caller asked)                   */
#if CGL_PHYS2D_MAX_SPRINGS > 0
    cgl_phys2d_spring_t spring[CGL_PHYS2D_MAX_SPRINGS]; /**< the constraint pool */
    uint16_t spring_count; /**< live slots, 0..CGL_PHYS2D_MAX_SPRINGS          */
#endif
#if CGL_PHYS2D_MAX_CAPSULES > 0
    cgl_phys2d_capsule_t capsule[CGL_PHYS2D_MAX_CAPSULES]; /**< the barrier pool */
    uint16_t capsule_count; /**< live slots, 0..CGL_PHYS2D_MAX_CAPSULES        */
#endif
    /* --- time scale (Q8); see the block above the type for the two entry points - */
    uint16_t time_scale; /**< 0 = frozen, CGL_PHYS2D_TIME_ONE = real time       */
    uint16_t time_accum; /**< sub-step remainder, always < CGL_PHYS2D_TIME_ONE   */
} cgl_phys2d_t;

/* The pool index `cgl_phys2d_spring_add()` returns is an `int` and the live count is a
   `uint16_t`, so 32767 is the binding bound -- the same reasoning as the body pool's
   `_Static_assert` above, and it is checked here rather than trusted because the
   spring pool is an optional knob that a consumer is invited to raise. */
_Static_assert(CGL_PHYS2D_MAX_SPRINGS >= 0 && CGL_PHYS2D_MAX_SPRINGS <= 32767,
               "CGL_PHYS2D_MAX_SPRINGS must be 0..32767 (0 = the constraint pass is compiled out)");

/**
 * Size of the body pool: the run time `capacity` with caller storage, the compile
 * time `CGL_PHYS2D_MAX_BODIES` otherwise.
 *
 * This is a function and not a struct member on purpose: in the embedded form the
 * member would be a constant stored in RAM, and `sizeof(cgl_phys2d_t)` is part of the
 * module's published cost. `CGL_EXT_INLINE` + a literal folds to the same constant the
 * old `w->count >= CGL_PHYS2D_MAX_BODIES` comparison used, so the embedded form
 * compiles to exactly the same code as before this phase.
 */
CGL_EXT_INLINE uint16_t cgl_phys2d_capacity(const cgl_phys2d_t *w)
{
#if CGL_PHYS2D_USER_STORAGE
    return w->capacity;
#else
    (void)w;
    return (uint16_t)CGL_PHYS2D_MAX_BODIES;
#endif
}

#if CGL_PHYS2D_USER_STORAGE
/**
 * Pack a caller-declared storage block into the descriptor `cgl_phys2d_init_storage()`
 * wants. `body`/`next`/`cell_head` must have `cap` / `cap` / `CGL_PHYS2D_GRID_CELLS`
 * entries; see `CGL_PHYS2D_STORAGE_BYTES()`.
 */
CGL_EXT_INLINE void cgl_phys2d_storage(cgl_phys2d_storage_t *st, cgl_phys2d_body_t *body,
                               int16_t *next, int16_t *cell_head, uint16_t cap)
{
    st->body = body;
    st->next = next;
    st->cell_head = cell_head;
    st->capacity = cap;
}

/**
 * Bind a world to caller storage: the only way to get a usable world in this
 * mode (there are no embedded arrays to fall back on).
 *
 * Returns false, and leaves the world unusable so that a later `cgl_phys2d_step()` on
 * it does nothing, when the storage cannot hold a world: a null array, a zero
 * capacity, or a capacity beyond what the `int16_t` pool indices can address.
 *
 * **The storage has to outlive the world**, and one storage belongs to exactly one
 * world: the world holds pointers into it, and two worlds sharing one storage
 * would corrupt each other silently.
 */
bool cgl_phys2d_init_storage(cgl_phys2d_t *w, const cgl_phys2d_storage_t *st);

#endif /* CGL_PHYS2D_USER_STORAGE */

/** Reset the world to empty (keeps the storage). */
void cgl_phys2d_reset(cgl_phys2d_t *w);

/** Add a body, returns its index or -1 when the pool is full. */
int cgl_phys2d_add(cgl_phys2d_t *w, int16_t x, int16_t y, int16_t vx, int16_t vy,
               int16_t r, uint16_t flags);

/** Integrate one fixed step (1/60 s) and resolve all contacts. */
void cgl_phys2d_step(cgl_phys2d_t *w);

/* -------------------------------------------------------------------------- */
/* Spring API                                                                 */
/*                                                                            */
/* Every function here is compiled in every build, including the default one    */
/* where `CGL_PHYS2D_MAX_SPRINGS` is 0. In that build they refuse and count     */
/* (see `cgl_phys2d_spring_rejected()`); they do not fail to link. Turning the   */
/* knob on is therefore a change of one value, not a change of call sites.       */
/* -------------------------------------------------------------------------- */

/**
 * Add a spring. Returns its slot, or -1 when the request is **refused**.
 *
 * Refused, and counted, when: the pool is full, the pool does not exist
 * (`CGL_PHYS2D_MAX_SPRINGS == 0`), `a == b`, `rest < 0`, or either body index is
 * past `w->count`. Two of those deserve a word:
 *
 *   - **`rest < 0` is not clamped to 0.** A negative rest length is a caller
 *     mistake (a distance cannot be negative), and silently turning it into a
 *     slack spring would hide it.
 *   - **the indices are checked against `count` at add time**, so bodies must be
 *     added first. A spring is a fact about two existing bodies; accepting an
 *     index that does not exist yet would make "which body is this" a question
 *     with an answer that changes later.
 *
 * The spring is applied to **both** endpoints. A kinematic endpoint does not move
 * (its inverse mass is 0), so "spring to a fixed anchor" is a spring to a
 * kinematic body -- which is also how a drag-to-pointer behaves (see the note on
 * grabbing in the CytGL manual, section 25.5).
 */
int cgl_phys2d_spring_add(cgl_phys2d_t *w, const cgl_phys2d_spring_t *s);

/** Rewrite slot `i` in place (same validation). False = refused and counted. */
bool cgl_phys2d_spring_set(cgl_phys2d_t *w, uint16_t i, const cgl_phys2d_spring_t *s);

/** Free slot `i`. False when there was nothing to free; never counted. */
bool cgl_phys2d_spring_remove(cgl_phys2d_t *w, uint16_t i);

/** Live springs (`a >= 0`), 0 in a build without the pool. */
uint16_t cgl_phys2d_spring_count(const cgl_phys2d_t *w);

/** Slot `i`, or NULL for a free slot / no such slot / no pool at all. */
const cgl_phys2d_spring_t *cgl_phys2d_spring_at(const cgl_phys2d_t *w, uint16_t i);

/** Cumulative refused `cgl_phys2d_spring_add()` / `_set()` calls; normally 0. */
uint32_t cgl_phys2d_spring_rejected(void);

/* -------------------------------------------------------------------------- */
/* Capsule API                                                                */
/*                                                                            */
/* Same shape as the spring API, and for the same reason: every function is     */
/* compiled in every build, including the default one where `CGL_PHYS2D_MAX_    */
/* CAPSULES` is 0. In that build they refuse and count; they do not fail to      */
/* link, so turning the knob on is a change of one value and not of call sites.  */
/* -------------------------------------------------------------------------- */

/**
 * Add a capsule. Returns its slot, or -1 when the request is **refused**.
 *
 * Refused, and counted, when: the pool is full, the pool does not exist
 * (`CGL_PHYS2D_MAX_CAPSULES == 0`), `r < 0`, `r > CGL_PHYS2D_CAPSULE_MAX_R_Q4`, or
 * an endpoint leaves `+-CGL_PHYS2D_CAPSULE_LIMIT_Q4` (see the derivation above the
 * type). The bounds are refusals rather than clamps for the module's usual reason:
 * a capsule the size of the `int16_t` range would overflow the narrow phase's
 * `int32` products, and silently wrapping a caller's coordinate is how that becomes
 * "the ball fell through the wall on some builds".
 *
 * Unlike a spring, a capsule does **not** refer to bodies, so it may be added
 * before, after or without any: it is a fact about the world, not about a pair.
 */
int cgl_phys2d_capsule_add(cgl_phys2d_t *w, const cgl_phys2d_capsule_t *c);

/** Rewrite slot `i` in place (same validation). False = refused and counted. */
bool cgl_phys2d_capsule_set(cgl_phys2d_t *w, uint16_t i, const cgl_phys2d_capsule_t *c);

/** Free slot `i`. False when there was nothing to free; never counted. */
bool cgl_phys2d_capsule_remove(cgl_phys2d_t *w, uint16_t i);

/** Live capsules, 0 in a build without the pool. */
uint16_t cgl_phys2d_capsule_count(const cgl_phys2d_t *w);

/** Slot `i`, or NULL for a free slot / no such slot / no pool at all. */
const cgl_phys2d_capsule_t *cgl_phys2d_capsule_at(const cgl_phys2d_t *w, uint16_t i);

/** Cumulative refused `cgl_phys2d_capsule_add()` / `_set()` calls; normally 0. */
uint32_t cgl_phys2d_capsule_rejected(void);

/* -------------------------------------------------------------------------- */
/* Time scale API                                                             */
/* -------------------------------------------------------------------------- */

/**
 * Set the world's time scale, Q8: 0 = frozen, `CGL_PHYS2D_TIME_ONE` = real time.
 *
 * Values above `CGL_PHYS2D_TIME_ONE` are clamped and counted
 * (`cgl_phys2d_time_clamped()`): this is a slow-motion knob, not a fast-forward
 * one. A scale above real time would make `cgl_phys2d_advance()` run more than one
 * sub-step per frame, and with it every "one frame, one integration" assumption the
 * rest of the module is documented around -- so the range is closed at real time
 * rather than opened with an implicit cap on steps-per-frame.
 *
 * Setting the value it already has is a no-op (it is just a store).
 */
void cgl_phys2d_set_time_scale(cgl_phys2d_t *w, uint16_t scale_q8);

/** The current scale, Q8 (a freshly reset world is at `CGL_PHYS2D_TIME_ONE`). */
uint16_t cgl_phys2d_time_scale(const cgl_phys2d_t *w);

/** The sub-step remainder, Q8, always < `CGL_PHYS2D_TIME_ONE`. For diagnostics. */
uint16_t cgl_phys2d_time_accum(const cgl_phys2d_t *w);

/**
 * Advance the world by **one frame of scaled time**: feed the accumulator and run
 * zero or one `cgl_phys2d_step()`. Returns how many sub-steps ran (0 or 1).
 *
 * `accum += scale`, then `while (accum >= TIME_ONE) { accum -= TIME_ONE; step(); }`
 * -- which is at most one iteration, because the scale cannot exceed real time. So
 * with the scale at `CGL_PHYS2D_TIME_ONE` this is *exactly* a `cgl_phys2d_step()`
 * with two integer additions in front of it, and the test suite pins that byte for
 * byte. The accumulator is what makes the 0.4x case exact rather than alternating:
 * at 128 this returns 1, 0, 1, 0 and at 200 it returns 0, 1, 1, 1, 0 -- the long
 * run rate is the scale, with no drift and no floating point.
 *
 * The return value is there for the caller that has per-frame work of its own: it
 * is "did the world actually move", which is the question a HUD, a sound trigger or
 * a "the ball is about to hit" check wants to ask.
 */
uint8_t cgl_phys2d_advance(cgl_phys2d_t *w);

/** Cumulative `cgl_phys2d_set_time_scale()` calls whose argument was clamped to
 *  real time; normally 0. */
uint32_t cgl_phys2d_time_clamped(void);

/** Convert a fixed point value to pixels (truncating).
    CGL_EXT_INLINE: the renderer calls this twice per body per band, and a call
    per conversion measurably costs more than the shift itself. The macro (and
    what it degrades to on an unfamiliar compiler) is documented in
    `cgl_ext_basis.h`. */
CGL_EXT_INLINE int16_t cgl_phys2d_to_px(int16_t q)
{
    return (int16_t)(q >> CGL_PHYS2D_SHIFT);
}

#endif /* CGL_PHYS2D_H */
