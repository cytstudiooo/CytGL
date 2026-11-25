// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    app_fx_config.h
  * @brief   Which animation effects this build contains -- the application's side
  *          of the module's off switch.
  *
  *  Why this file exists
  *  --------------------
  *  The module has its own switch (`CGL_CFG_PARTICLES`, see
  *  `include/ext/cgl_particles_config.h`), and it removes the **code**. It cannot remove the
  *  **storage**: a page that declares a particle system as a static member still
  *  pays for those bytes when the engine is compiled out, because the bytes are the
  *  application's, not the module's. This header is where that decision lives.
  *
  *  What each switch actually buys, in this application
  *  ---------------------------------------------------
  *  | Switch | Effect | RAM back | Flash back |
  *  |---|---|---|---|
  *  | `APP_FX_PARTICLES 0` | no bullet time page: its widget tree, its HUD labels and its `cgl_particles_t` pointer all go | ~1.2 KB (`app_page_bullet_t`) | ~2.6 KB |
  *  | `APP_FX_FLIPCLOCK 0` | no split-flap clock page: six digits of state, three labels, the two custom widgets, and its row in the menu (the row is compiled out, not left dead) | ~0.6 KB (`app_page_flipclock_t`) | ~7.6 KB |
 *  | `APP_FX_SHOWCASE 0` | no gallery / particles / rigid-body pages, and no showcase submenu: their widget trees, their simulation storage (three `cgl_emitter_storage_t` and one `cgl_phys2d_t`), and the submenu's row all go. It is by far the largest of the three switches, because it is the only one that brings a physics world with it | dominated by the 13 KB `cgl_phys2d` world plus ~6 KB of emitter pools | see chapter 28.5 |
  *
  *  The flip clock's two numbers are **measured**, not guessed: building the H563
  *  demo with the switch at 1 and at 0 gives .text 107 328 vs 99 708 and .bss
  *  34 632 vs 34 064 (arm-none-eabi-size), i.e. 7 620 bytes of flash and 568 bytes
  *  of RAM. Most of that flash is the digit face itself (2.5 KB of 40x50 glyphs, see
  *  `FLIP_FACE` in app_page_flipclock.h), which is why the figure moved when the page
  *  stopped magnifying the framework's 12x24 font. The G431 demo's image is the same
  *  size either way, because its project sets the switch to 0: the page is not in
  *  that build at all.
  *
  *  WARNING: `APP_FX_FLIPCLOCK` is the one switch here that needs **no module**
  *  beside it: that page is built on cgl_canvas / cgl_font / cgl_math / cgl_label
  *  and on nothing configurable, so it stands alone and there is no combination of
  *  it with a module switch for the checks below to catch.
 *
 *  `APP_FX_SHOWCASE` is the other extreme: it needs the emitter **and** two
 *  `cgl_phys2d` pool knobs, and both are checked below. Measured on the two shipped
 *  demos (chapter 28.5): the H563 project, which sets it to 1, links at `.text`
 *  137928 / `.data` 16 / `.bss` 57240 (`tools/verify_firmware_build.ps1 -Board
 *  H563`, which reads the lists and the defines out of the project file). The whole
 *  of chapter 28.6's work -- the key models of three pages, the particle page's
 *  backdrop and the order the emitters build their ramps in -- moved that number by
 *  **+36 bytes** from the 137892 recorded before it, and 4 of those bytes are the
 *  build script's source ordering rather than the code. The G431 project, which sets
 *  the switch to 0, is unaffected: 75180/16/32720 before and after, and in that
 *  image the four pages' `.text` / `.data` / `.bss` are all 0x0 in the linker map,
 *  i.e. `--gc-sections` removes the lot.
  *
  *  The particle pool itself (5.9 KB) is **borrowed** from the smash page's storage
  *  (see `smash_storage_t`) rather than owned by the bullet page, so switching the
  *  bullet page off does not return it: the smash page still needs those bytes, and
  *  they are the bigger of the two arms (a 12.7 KB `cgl_phys2d` world).
  *
  *  Combine it with the module switch when the effect is not wanted at all:
  *
  *      -DAPP_FX_PARTICLES=0 -DCGL_CFG_PARTICLES=0
  *
  *  `CGL_CFG_PARTICLES=0` alone would leave `app_page_bullet.c` calling functions
  *  that no longer exist, which is why this file also gates that translation unit:
  *  a build that collects its sources per directory (this repository's firmware
  *  build does) compiles `app_page_bullet.c` whether or not the page is registered.
  *
  *  The menu copes on its own: item "Bullet Time" is built from `ctx->app`
  *  (`menu__target()`), so a page that this build leaves out is simply an item that
  *  shows but does nothing -- the same state a host test that does not build the
  *  page is already in.
  ******************************************************************************
  */
#ifndef APP_FX_CONFIG_H
#define APP_FX_CONFIG_H

/* The module's own switches, so that the consistency checks below are possible here
   (the includes resolve through `include/`, which is on the application's include path). */
#include <ext/cgl_particles_config.h>
#include <ext/cgl_debris_config.h>
#include <ext/cgl_bounce_config.h>
#include <ext/cgl_emitter_config.h>
#include <ext/cgl_phys2d_config.h>
#include <cytgl/cytgl_config.h> /* CGL_CFG_IMAGE_MAX_SCALE, for the check below */

/** 1 = the smash page (the shatter effect) is part of this build. **This is the
    switch that returns RAM**, because the smash page is the one that declares the
    shared storage (a 12.7 KB `cgl_phys2d` world plus its camera/sorter). */
#ifndef APP_FX_SMASH
#define APP_FX_SMASH 1
#endif

/** 1 = the bullet time page is part of this build; 0 = it is removed (page, table
    row, links entry and translation unit). See the cost table above. */
#ifndef APP_FX_PARTICLES
#define APP_FX_PARTICLES 1
#endif

/** 1 = the split-flap (flip) clock page is part of this build; 0 = it is removed
    (page, menu row, links entry and translation unit).
 *
 *  It is the one page that brings **no module and no RAM of its own** -- it is a
 *  widget tree, six digits of state and the framework's own integer trigonometry --
 *  so it is off by default and each board's project decides: the H563 demo
 *  (2 MB flash, 640 KB RAM) builds it, the G431 demo (128 KB flash, 32 KB RAM)
 *  leaves it out. Set it from the project file's `Defines`
 *  (`APP_FX_FLIPCLOCK=1`) or from the command line, exactly like the two switches
 *  above.
 *
 *  WARNING: this switch is not about the *page* only. With it at 0 the menu does
 *  not merely show a dead item -- the row is compiled out entirely, which is why
 *  app_page_menu.h derives `APP_MENU_ITEMS` from it instead of hard coding 4. */
#ifndef APP_FX_FLIPCLOCK
#define APP_FX_FLIPCLOCK 0
#endif

/** 1 = the three **showcase pages** are part of this build: the gallery (layout +
    gradients + soft edges + blur + the new widgets), the particle/gesture page, and
    the rigid-body page (capsules + springs + the world's time scale).
 *
 *  They are pure demonstration -- nothing the product needs -- so, like the
 *  split-flap clock, the reference small board leaves them out and the big one
 *  builds them. Set it from the project file's `Defines`:
 *
 *      G431 (128 KB flash / 32 KB RAM)   APP_FX_SHOWCASE=0   (the default)
 *      H563 (2 MB flash  / 640 KB RAM)   APP_FX_SHOWCASE=1
 *
 *  Two of the three pages need build knobs of their own, and they are **layout**
 *  knobs (they change `sizeof(cgl_phys2d_t)`), so they belong in the same project
 *  file rather than in one page's source:
 *
 *      CGL_PHYS2D_MAX_CAPSULES=8   the rigid page's walls
 *      CGL_PHYS2D_MAX_SPRINGS=8    the rigid page's links
 *
 *  The `#error`s below say so out loud instead of letting the page fail to link
 *  ("undefined reference to cgl_phys2d_capsule_add" names a function, not the knob
 *  somebody forgot).
 */
#ifndef APP_FX_SHOWCASE
#define APP_FX_SHOWCASE 0
#endif

/** 1 = the **image page** is part of this build (cgl_image / cgl_sprite and the five
 *  baked astronaut assets); 0 = the page, its widget tree and its menu row are all
 *  gone.
 *
 *  This is the one switch in this file that is driven by **flash** rather than by
 *  RAM or by a module, and the numbers are the reason it exists. The reference
 *  small board has **128 KB of flash**; its build is already at 75180 B of `.text`,
 *  so the page's assets -- **49 800 B** of baked tables, of which the 14 frame strip
 *  alone is 22 400 -- do not fit beside it under any arrangement. The figure is the
 *  sum of the five descriptors' own `bytes` fields, and the page prints it on
 *  screen (`image__flash_bytes()`), so it cannot drift away from the assets it
 *  describes. The big board has
 *  2 MB and builds the page:
 *
 *      G431 (128 KB flash /  32 KB RAM)   APP_FX_IMAGE=0   (the default)
 *      H563 (  2 MB flash / 640 KB RAM)   APP_FX_IMAGE=1
 *
 *  Note what is **not** gated: the framework module itself (`cgl_image.h`,
 *  `src/core/cgl_image.c`) is in `CYTGL_SOURCES` unconditionally and has **no**
 *  `CGL_CFG_IMAGE` switch, because it carries no tables of its own -- every byte of
 *  it is the application's asset, so `libcytgl.a` pulls the object file in only
 *  when something references a `cgl_image_*` symbol and `--gc-sections` drops the
 *  rest. The measured effect is in the chapter on images: the G431 image is
 *  byte-for-byte unchanged by this whole piece of work.
 *
 *  The page's **RAM** is negligible by comparison (a `cgl_image_t` is 104 B and a
 *  `cgl_sprite_t` is 120 B, and the page owns five of them), which is the point
 *  worth stating: for images, flash is the budget and RAM never was.
 */
#ifndef APP_FX_IMAGE
#define APP_FX_IMAGE 0
#endif

/* --- the switches have to agree with each other and with the modules --------
 *
 * These are `#error`s rather than silent fallbacks on purpose: every combination
 * below produces a link error or, worse, a page reading bytes that belong to another
 * engine, and "the build stopped with a sentence" beats "the screen showed garbage".
 */
#if APP_FX_PARTICLES && !APP_FX_SMASH
#error "the bullet time page borrows the smash page's storage (smash_storage_t): APP_FX_PARTICLES=1 needs APP_FX_SMASH=1"
#endif
#if APP_FX_PARTICLES && !CGL_CFG_PARTICLES
#error "APP_FX_PARTICLES=1 needs the particle engine: drop the page (APP_FX_PARTICLES=0) or keep the engine (CGL_CFG_PARTICLES=1)"
#endif
#if APP_FX_SMASH && !CGL_CFG_DEBRIS
#error "APP_FX_SMASH=1 needs the shatter module: drop the page (APP_FX_SMASH=0) or keep the module (CGL_CFG_DEBRIS=1)"
#endif
#if APP_FX_SMASH && !CGL_CFG_BOUNCE
#error "APP_FX_SMASH=1 needs the gravity ball: drop the page (APP_FX_SMASH=0) or keep the effect (CGL_CFG_BOUNCE=1)"
#endif
#if APP_FX_SHOWCASE && !CGL_CFG_EMITTER
#error "APP_FX_SHOWCASE=1 needs the screen-space emitter: drop the pages (APP_FX_SHOWCASE=0) or keep the engine (CGL_CFG_EMITTER=1)"
#endif
#if APP_FX_SHOWCASE && (CGL_PHYS2D_MAX_CAPSULES == 0)
#error "APP_FX_SHOWCASE=1 needs the capsule pool: define CGL_PHYS2D_MAX_CAPSULES (e.g. 8) in the project's Defines, or drop the pages"
#endif
#if APP_FX_SHOWCASE && (CGL_PHYS2D_MAX_SPRINGS == 0)
#error "APP_FX_SHOWCASE=1 needs the constraint pool: define CGL_PHYS2D_MAX_SPRINGS (e.g. 8) in the project's Defines, or drop the pages"
#endif
#if APP_FX_IMAGE && (CGL_CFG_IMAGE_MAX_SCALE < 1)
#error "APP_FX_IMAGE=1 needs a usable upscale cap: CGL_CFG_IMAGE_MAX_SCALE is below 1"
#endif

#endif /* APP_FX_CONFIG_H */
