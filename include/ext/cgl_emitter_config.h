// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_emitter_config.h
  * @brief   cgl_emitter - compile time configuration: the off switch and the two
  *          numbers that decide the RAM bill.
  *
  *  What this module is
  *  -------------------
  *  A screen space, programmable particle **emitter**: a descriptor (spawn shape,
  *  direction cone, speed range, lifetime range, acceleration, colour ramp over
  *  life, one collider) plus a pool of particles, driven by a rate or by explicit
  *  bursts. It is the "fire / smoke / sparks / press ripple" half of the particle
  *  story; the 3D orbiting-camera half is `cgl_particles`.
  *
  *  Why there are two particle modules rather than one bigger one: see the long
  *  note at the top of `cgl_emitter.h`. The short version is that
  *  `cgl_particles`'s 12 byte particle is a *published* invariant (the smash
  *  page's storage overlay is sized from `sizeof(cgl_particles_t)`, and the header
  *  carries a `_Static_assert` plus a WARNING to say so), its world is a fitted
  *  +-120 px Q8.8 3D scene, and it has no emission-over-time at all -- so the three
  *  things this module adds (per-particle colour, emission rate, collision) could
  *  not be bolted on without trading away that invariant and retuning an effect
  *  that already looks right.
  *
  *  It comes in two halves, and the split is the module's contract (the same rule
  *  `cgl_particles` and `cgl_phys2d` follow):
  *
  *      cgl_emitter_view.[ch]   the band painter: knows cgl_canvas_t
  *              |
  *      cgl_emitter.[ch]        the engine: descriptor, spawn, integrate, collide,
  *                              the colour ramp. Includes nothing but
  *                              <stdint.h>/<stdbool.h>/<stddef.h> plus the
  *                              module's own `cgl_ext_basis.h`, so it builds and
  *                              unit-tests with no UI framework in the graph.
  *
  *  **Not linked = 0 bytes.** The core library never lists this module and never
  *  includes it, so a build that does not ask for it pays nothing. The module also
  *  owns no static storage: every byte it uses is in the caller's storage block or
  *  on the caller's stack.
  *
  *  Turning it off when the sources ARE compiled
  *  --------------------------------------------
  *  Opt-in linking is the normal way not to pay for this module and needs no macro.
  *  There is one case where it is not enough: a build that collects its sources per
  *  **directory** (this repository's own firmware build does exactly that -- see
  *  `tools/verify_firmware_build.ps1`) compiles every `.c` under `src/ext/` whether
  *  or not anybody calls into it. For that build, `CGL_CFG_EMITTER 0` compiles the
  *  engine and the painter down to empty translation units:
  *
  *      cmake --build ... -DCMAKE_C_FLAGS=-DCGL_CFG_EMITTER=0
  *
  *  The application side has to co-operate for the RAM to actually come back: a
  *  page that declares `cgl_emitter_storage_t` as a static member still pays for
  *  those bytes even when the engine is compiled out.
  ******************************************************************************
  */
#ifndef CGL_EMITTER_CONFIG_H
#define CGL_EMITTER_CONFIG_H

/* --------------------------------------------------------------------------
 * 1. The off switch
 *
 * 1 (the default) = the engine and the painter are compiled normally.
 * 0 = both translation units compile to nothing at all.
 *
 * WARNING: this is a **build-wide** switch, in the same sense as
 * `CGL_CFG_PARTICLES`: two translation units that see different values cannot
 * share a `cgl_emitter_t`. Put it in the build system, not in one file's local
 * defines.
 * ------------------------------------------------------------------------ */
#ifndef CGL_CFG_EMITTER
#define CGL_CFG_EMITTER 1
#endif

/* --------------------------------------------------------------------------
 * 2. The pool -- the RAM bill
 *
 * CGL_EMITTER_MAX  particles the pool holds, 16 B each.
 *
 * The reference number is deliberately *small* next to `CGL_PARTICLES_MAX` (500),
 * and the reason is not the particle size: it is that the two modules answer
 * different questions. 500 is "one frame of a bursting logo, everything at once";
 * an emitter is "a continuous effect that a page keeps running", where the whole
 * point of a rate is that particles are recycled as they die. 128 particles at
 * 60 Hz is a two second lifetime and a steady stream, which covers fire, smoke,
 * a spark fountain and a button ripple with room to spare.
 *
 * 128 x 16 B = 2048 B, and that is the number to compare against the alternative:
 * growing the 12 byte `cgl_particles` record to carry a colour would have cost
 * 2 B on 500 particles (1000 B) *plus* a 17 % increase in the smash page's
 * storage overlay. The two together are why this is a separate pool.
 *
 * WARNING: `cgl_emitter_init()` compares the caller's byte count against
 * `CGL_EMITTER_STORAGE_BYTES(CGL_EMITTER_MAX)` and **refuses** a short buffer, so
 * raising this without re-sizing the caller's storage turns every `init` into a
 * silent NULL. `cgl_emitter_storage_t` is the easy way to stay in step.
 * ------------------------------------------------------------------------ */
#ifndef CGL_EMITTER_MAX
#define CGL_EMITTER_MAX 128
#endif

/* --------------------------------------------------------------------------
 * 3. Colour ramp stops
 *
 * The number of (t, colour, alpha) stops a `cgl_emitter_desc_t` can carry. Three
 * is the useful working value (a spark is white-hot -> orange -> dark red), four
 * leaves one for a "flash" at the very start. Past that the ramp stops being a
 * ramp and becomes a table, and the cost is per emitter, not per particle, so
 * raising this is cheap -- but it is also rarely the answer: a fire and a smoke
 * plume express themselves through *different emitters*, not through a longer
 * gradient.
 *
 * A smaller value cannot be chosen: a ramp with one stop is a constant colour, and
 * "fade out over life" needs a second stop to fade *to*. The two are the minimum
 * that can express the module's own feature set, so the assert below is a
 * contract rather than a preference.
 * ------------------------------------------------------------------------ */
#ifndef CGL_EMITTER_RAMP_STOPS
#define CGL_EMITTER_RAMP_STOPS 4
#endif

/* --------------------------------------------------------------------------
 * 4. Panel size the default cull box is derived from
 *
 * Same trick as `cgl_particles_config.h`: if the framework's own
 * `cytgl_config.h` has already been included, its screen size is used, so
 * retargeting the panel retargets this with it -- there is exactly one source of
 * truth for panel geometry in this project. The include is optional on purpose:
 * the engine and its host tests build with no framework header in the graph at
 * all, and then the reference panel is used.
 * ------------------------------------------------------------------------ */
#if defined(CGL_CFG_SCREEN_W) && defined(CGL_CFG_SCREEN_H)
#define CGL_EMITTER_SCREEN_W CGL_CFG_SCREEN_W
#define CGL_EMITTER_SCREEN_H CGL_CFG_SCREEN_H
#else
#define CGL_EMITTER_SCREEN_W 320
#define CGL_EMITTER_SCREEN_H 172
#endif

_Static_assert(CGL_EMITTER_MAX >= 1 && CGL_EMITTER_MAX <= 32767,
               "CGL_EMITTER_MAX must be 1..32767: the pool is scanned with a uint16_t index");
_Static_assert(CGL_EMITTER_RAMP_STOPS >= 2 && CGL_EMITTER_RAMP_STOPS <= 16,
               "a colour ramp over life needs at least a start and an end stop (2), "
               "and more than 16 is a table rather than a ramp");

#endif /* CGL_EMITTER_CONFIG_H */
