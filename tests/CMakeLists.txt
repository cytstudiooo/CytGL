# SPDX-License-Identifier: Apache-2.0
# Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
#
# ============================================================================
#  CytGL host (PC) test suite
#
#  These tests compile the REAL framework sources (nothing is stubbed) and run
#  them against mock display drivers that write into memory arrays. That means
#  every assertion below exercises shipping code paths, pixel for pixel.
#
#  Build & run:
#      cmake -B build/host -DCYTGL_BUILD_TESTS=ON
#      cmake --build build/host
#      ctest --test-dir build/host --output-on-failure
#
#  NOTE: all relative paths in this file resolve against THIS directory, i.e.
#  <repo>/tests. Source files therefore appear as `alpha_host_test.c`, not
#  `tests/alpha_host_test.c`.
# ============================================================================

# ---------------------------------------------------------------------------
# Where the demo application lives. Several tests deliberately drive the real
# demo pages to prove the framework survives a realistic workload.
#
# WARNING: this pointed at `examples/STM32G431CBU6_CytStudio_Demo` until the two
# STM32 demos were de-duplicated and their shared `App/`, `BSP/` and `Devices/`
# trees moved to `examples/common/`. Nothing failed loudly when that happened --
# the *test* build broke with "ninja: error: ...app_page_smash.c, missing and no
# known rule to make it", which names a file rather than the directory that moved.
# The shared tree is what the tests want: they drive the pages, and the pages are
# shared, while everything under the board directory is board-specific (a linker
# script, CubeMX's HAL, the .ioc) and none of it is compiled here.
# ---------------------------------------------------------------------------
set(CYTGL_DEMO "${CMAKE_CURRENT_SOURCE_DIR}/../examples/common")

# The optional module's two trees: `src/ext/` holds its sources and `include/ext/`
# its public API, which is reached as `<ext/...>` through the `include/` root --
# the same way `src/core/cgl_anim.c` reaches `<cytgl/cgl_anim.h>`. The tests that
# drive the demo pages compile its sources next to the widgets, exactly like the
# firmware does (see the NOTE on DEMO_SRC below); the tests that only exercise the
# module link the `cytgl_ext` target instead.
set(CYTGL_EXT_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../src/ext")
set(CYTGL_EXT_INC "${CMAKE_CURRENT_SOURCE_DIR}/../include")

# Framework sources come from the real library target, so the tests can never
# drift from what ships.
set(CGL_TEST_LIBS cytgl)

# Demo application sources used by the integration tests.
# NOTE: app_ui.c / app.c are deliberately NOT here: they sit on the board port
# (cgl_port.c), which pulls in board_lcd.h and st7789.h, i.e. real hardware. The
# tests assemble their own app harness -- their own cgl_display_t / cgl_screen_t --
# instead.
#
# NOTE: the module's cgl_phys2d.c / cgl_iso2d.c are listed here (rather than being taken
# from the optional `cytgl_ext` target) on purpose: these tests compile the module
# as loose sources next to the demo widgets, which is exactly how the firmware
# builds it. `ext_smoke_test` and `ext_example` below are the tests that go through
# the target.
set(DEMO_SRC
    ${CYTGL_EXT_SRC}/cgl_phys2d.c
    ${CYTGL_EXT_SRC}/cgl_iso2d.c
    ${CYTGL_EXT_SRC}/cgl_debris.c
    ${CYTGL_EXT_SRC}/cgl_debris_view.c
    ${CYTGL_EXT_SRC}/cgl_bounce.c
    ${CYTGL_EXT_SRC}/cgl_bounce_view.c
    ${CYTGL_DEMO}/App/app_page_smash.c
    ${CYTGL_EXT_SRC}/cgl_particles.c
    ${CYTGL_EXT_SRC}/cgl_particles_view.c
    ${CYTGL_EXT_SRC}/cgl_particles_tables.c
    ${CYTGL_DEMO}/App/app_page_bullet.c
    ${CYTGL_DEMO}/App/app_page_menu.c
    ${CYTGL_DEMO}/App/app_page_info.c
    ${CYTGL_DEMO}/App/app_page_clock.c
    ${CYTGL_DEMO}/App/app_page_flipclock.c
)

set(DEMO_INC
    ${CYTGL_DEMO}/App
    ${CYTGL_EXT_INC}           # the module's public API: <ext/cgl_phys2d.h> (moved out of App/)
    ${CYTGL_DEMO}/BSP          # app_page_menu.c / app_page_smash.c include board_key.h
)

# The demo's own effect switches (App/app_fx_config.h) are **application**
# configuration, not test configuration. The test suite names those pages
# explicitly in DEMO_SRC, so it forces the switches **on**: an application that
# turns an effect off (which frees the smash page's 12.7 KB world) must not be
# able to empty a translation unit out from under a test. Without this, a local
# `APP_FX_SMASH=0` turns into "render_test, bullet_test, bounce_test and
# bullet_frames fail to link", which tells a reader nothing about what broke.
set(DEMO_DEFINES APP_FX_SMASH=1 APP_FX_PARTICLES=1 APP_FX_FLIPCLOCK=1)

# Applied to every test target in this directory (the pure-framework tests do not
# include app_fx_config.h, so it is a no-op for them). One place, because the
# alternative -- the same two defines repeated on six `cgl_add_host_test` calls --
# is exactly how one of them ends up missing.
add_compile_definitions(${DEMO_DEFINES})

# The snapshot tests write PPM/BMP frames to a *relative* `build/` path. Create
# that directory up front so the very first run does not silently skip every
# image (the writers report a failure and the assertions that read the images
# back then fail for an unrelated reason).
file(MAKE_DIRECTORY ${CMAKE_BINARY_DIR}/build)

# ---------------------------------------------------------------------------
# Helper: declare one host test executable.
#
#   cgl_add_host_test(<name> SOURCES ... [INCLUDES ...] [LIBS ...] [DEFINES ...] [ARGS ...] [NOTEST])
#
# Every test is registered with CTest and runs with the build directory as its
# working directory, so files it writes (PPM/BMP snapshots) land in a
# predictable place next to the executable.
#
# LIBS is for targets a single test needs on top of the framework (currently only
# the optional `cytgl_ext`); the common case stays "link cytgl and nothing else".
# DEFINES is for a test that deliberately builds a source in a different
# *configuration* than the library does (see `user_storage_test` below).
#
# NOTEST builds the executable and registers **nothing** with CTest. It exists for
# `anim_frames` at the bottom of this file: that one is a *recorder*, not an
# assertion -- it writes a few hundred PPM frames per scene (tens of megabytes) so
# that `tools/ppm2gif.py` can assemble a GIF from them. Registering it would make a
# plain `ctest` run dump images for minutes and call it a pass, which is exactly the
# kind of "the suite is green, so the code is fine" that this suite avoids.
# ---------------------------------------------------------------------------
function(cgl_add_host_test name)
    cmake_parse_arguments(T "NOTEST" "" "SOURCES;INCLUDES;ARGS;LIBS;DEFINES" ${ARGN})

    if(NOT T_SOURCES)
        message(FATAL_ERROR "cgl_add_host_test(${name}): no SOURCES given")
    endif()

    add_executable(${name} ${T_SOURCES})
    target_link_libraries(${name} PRIVATE ${CGL_TEST_LIBS} ${T_LIBS})
    target_include_directories(${name} PRIVATE ${T_INCLUDES})
    target_compile_definitions(${name} PRIVATE ${T_DEFINES})

    if(CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${name} PRIVATE -Wall -Wextra -Wpedantic)
    endif()

    set_target_properties(${name} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
        FOLDER "tests")

    if(NOT T_NOTEST)
        add_test(NAME ${name} COMMAND ${name} ${T_ARGS})
        set_tests_properties(${name} PROPERTIES
            WORKING_DIRECTORY ${CMAKE_BINARY_DIR})
    endif()
endfunction()

# ---------------------------------------------------------------------------
# 1. Pure framework tests (no application code at all)
# ---------------------------------------------------------------------------

# The on-board key state machine, including the double-tap window that the whole
# "tap moves, double tap opens" interaction rests on. This is the one test that
# compiles a **BSP** source: board_key.c includes the project board.h, which names
# one STM32 project's CubeMX symbols, so tests/stub_bsp/board.h supplies the three
# pin macros plus a controllable HAL_GPIO_ReadPin. The state machine under test is
# the real one, byte for byte the firmware's.
cgl_add_host_test(board_key_test
    SOURCES board_key_host_test.c ${CYTGL_DEMO}/BSP/board_key.c
    INCLUDES ${CYTGL_DEMO}/BSP ${CMAKE_CURRENT_SOURCE_DIR}/stub_bsp)

# Group opacity: overlap must not double-blend, nesting, across bands,
# warp path, out of alpha levels, scratch must not leak.
cgl_add_host_test(alpha_test
    SOURCES alpha_host_test.c)

# Pages + clock + tween + subtree translation:
# fixed stepping, stall does not fast-forward, easing endpoints, page stack
# semantics, lifecycle ordering, frame-boundary commit, input lock, and the
# Genie warp geometry (p=0 identity, per-row step <= 1, conservative bounds,
# funnel is gap-free row by row with zero pixels outside the silhouette).
cgl_add_host_test(page_test
    SOURCES page_host_test.c)

# Widget tree rules that a screenshot cannot settle: the enforced child limit
# (CGL_CFG_WIDGET_MAX_CHILDREN used to be defined and read by nothing) and what hit
# testing does about CGL_WF_CLIP and about a deformed (warped) subtree.
cgl_add_host_test(widget_test
    SOURCES widget_host_test.c)

# The built-in bar widget, pixel by pixel: the value -> fill-length mapping
# (including the full int32 range, where an `int64`-free division is not optional),
# clamping, both orientations and both directions, the border ring and the
# segment separators, "it clears its own background", and "a setter damages only
# when the drawn pixels can really change". Writes build/bar_test.ppm/.bmp as a
# gallery of what it checked.
cgl_add_host_test(bar_test
    SOURCES bar_host_test.c
            test_image_out.c
    INCLUDES ${CMAKE_CURRENT_SOURCE_DIR})

# The colour ramps (cgl_gradient): the end points must be exact, the walk must
# be monotone, the division-free two-stop path and the dividing multi-stop path
# must agree to within the documented one LSB, and -- the part a picture hides
# completely -- both the row-pointer fast path and the per-pixel warp path must
# honour pan and clip to the pixel. Plus the two claims the ordered dither makes:
# a pixel may be moved one level and only upwards, and painting the ramp as
# CGL_CFG_BAND_H-row bands (the way cgl_display_present() really binds a canvas)
# must be **byte identical** to painting it as one whole-screen canvas -- the
# assertion that catches a dither re-anchored to the band, which every
# single-band test here would pass. Writes build/gradient_test.ppm/.bmp (every
# shape this file asserts about) and build/gradient_sky.ppm/.bmp (the ramp that
# showed the striping, dithered or -- with CGL_CFG_GRADIENT_DITHER = 0 -- not).
cgl_add_host_test(gradient_test
    SOURCES gradient_host_test.c
            test_image_out.c
    INCLUDES ${CMAKE_CURRENT_SOURCE_DIR})

# The one-shot layout engine (cgl_layout): packing with the gap counted between
# items and not after the last one, all three cross-axis alignments on both
# axes, equal splitting that ends flush and never differs by more than a pixel
# between slots, grid cells and spans, and -- the property that makes the engine
# usable at all -- overflow and rejection are *counted* rather than silently
# absorbed. Writes build/layout_test.ppm/.bmp, which is a layout rendered by the
# ordinary widget tree walker (there is no layout pass at draw time).
cgl_add_host_test(layout_test
    SOURCES layout_host_test.c
            test_image_out.c
    INCLUDES ${CMAKE_CURRENT_SOURCE_DIR})

# The push button (cgl_button), the first built-in widget that takes input:
# self-clearing including the rounded corners, press/release as states, "a click
# fires on release while pressed" (slide off and let go = no click), keys only
# reaching a focused button, disabled ignoring everything, and setters damaging
# only when the drawn pixels can really change. Writes build/button_test.ppm/.bmp
# as a gallery of the five looks.
cgl_add_host_test(button_test
    SOURCES button_host_test.c
            test_image_out.c
    INCLUDES ${CMAKE_CURRENT_SOURCE_DIR})

# Soft shapes, the shadow widget and the in-band box blur (cgl_blur): the ink
# budget of a feathered rectangle against the hard one (the row sum is the
# measurement, and the tolerance is the panel's own colour truncation), the ramp
# being symmetric about the shape's edge (the half-pixel mistake), a soft disc
# staying a circle with pi r^2 of ink, a box blur leaving a constant field and its
# own rectangle exactly alone, the band limit measured against a full-height
# canvas (horizontal-only detail is exact; vertical detail is not), and the shadow
# widget surviving a band that holds nothing but halo. Writes
# build/blur_test.ppm/.bmp as a gallery: card + round button with shadows, a
# frosted strip, a soft glow.
cgl_add_host_test(blur_test
    SOURCES blur_host_test.c
            test_image_out.c
    INCLUDES ${CMAKE_CURRENT_SOURCE_DIR})

# The draggable slider (cgl_slider): the value <-> pixel round trip (draw the
# handle, touch the pixel it was drawn on, get the value back), exact ends and
# clamping at both, "on_change fires on the user and not on the caller's own
# write", the round-capped drawing staying inside the frame, self-clearing, and
# vertical / reversed / disabled being the same widget rather than three special
# cases. Writes build/slider_test.ppm/.bmp.
cgl_add_host_test(slider_test
    SOURCES slider_host_test.c
            test_image_out.c
    INCLUDES ${CMAKE_CURRENT_SOURCE_DIR})

# The animated switch (cgl_toggle): the state flips at once while the pixels
# follow, one tween driving both the knob and the track so they cannot disagree,
# a snap and the end of an animation being the same pixels, "the release acts and
# only inside", keys needing focus, and self-clearing including the corners
# outside the capsule. Writes build/toggle_test.ppm/.bmp.
cgl_add_host_test(toggle_test
    SOURCES toggle_host_test.c
            test_image_out.c
    INCLUDES ${CMAKE_CURRENT_SOURCE_DIR})

# The gesture recogniser (cgl_touch): a state machine over time, so almost
# nothing here is visible in a picture. Tap vs drag at the slop boundary from
# both sides, "a swipe needs speed and not just distance" (the same displacement
# delivered over 150 ms and over 2 s), the four directions, LONG_PRESS arriving
# while the finger is down and exactly once, its graceful degradation when tick()
# is never called, the 32-bit millisecond wraparound, single-touch isolation, "a
# key press is not consumed by a gesture recogniser", and the two navigation
# helpers really requesting a navigation.
cgl_add_host_test(touch_test
    SOURCES touch_host_test.c)

# The tintable 1-bit icon (cgl_icon): the widget whose whole job is a **bit
# order**, so the order is measured first -- an asymmetric "L" mask read with a
# mirrored or transposed bit order lights a different corner of the frame, and
# every one of those corners is asserted. Also the bytes-per-row stride (a 12 px
# mask spans two bytes), self-clearing, `set_bits * scale^2` of ink exactly,
# alignment including a glyph wider than its frame, the disabled mix being the
# framework's own, refusals counted, and no-op setters damaging nothing. Writes
# build/icon_test.ppm/.bmp.
cgl_add_host_test(icon_test
    SOURCES icon_host_test.c
            test_image_out.c
    INCLUDES ${CMAKE_CURRENT_SOURCE_DIR})

# The image module (cgl_image): the first primitive that walks a two dimensional
# shape of its own, which is also the first place where a stride read as a width
# or a row bound rounded the wrong way still produces something that *looks like
# a picture*. So the claims are ordered so each hides a different bug from the one
# before it: band-by-band equals whole-screen for every format (no cross-band
# seam), a sub-rectangle view keeps the parent's row stride (the shear), MASK1
# agrees with cgl_icon byte for byte at zero tolerance (the shared bit order),
# COV8 blends to exactly cgl_color_blend_q8 (one blend formula), a colour key
# writes nothing at all, integer scale is exactly w*h*scale^2, and every refusal
# is counted. Writes build/image_test.ppm/.bmp.
cgl_add_host_test(image_test
    SOURCES image_host_test.c
            test_image_out.c
    INCLUDES ${CMAKE_CURRENT_SOURCE_DIR})

# The scrolling list (cgl_list): the first widget where one gesture has to mean two
# things, so the test is built around the arbitration rather than the picture. The
# view arithmetic is exact and clamped, `cgl_list_select()` scrolls the *least*
# amount that shows the row, the cursor follows the finger **down** while the
# callback fires on **release** and only when the gesture did not scroll, keys are
# deliberately not consumed (the framework has no key codes -- the page maps them
# onto move/activate), `on_select` is the user's and never the caller's, the two
# derived looks are the framework's own mixes, replacing the items clamps rather
# than resets, and the scrollbar's geometry is exact at both ends. Writes
# build/list_test.ppm/.bmp.
cgl_add_host_test(list_test
    SOURCES list_host_test.c
            test_image_out.c
    INCLUDES ${CMAKE_CURRENT_SOURCE_DIR})

# The radial primitives the framework never had (cgl_math + cgl_canvas_circle /
# _line_thick / _arc): the trig is compared against libm at all 65536 angles, a
# circle must be a circle (not a filled disc, not a spiral), a thick line must be
# the capsule it claims to be (round caps, no gaps on a steep slope), and an arc
# must stay on its annulus and honour its sweep. Writes build/arc_test.ppm/.bmp: a
# miniature dial drawn out of nothing but these primitives.
cgl_add_host_test(arc_test
    SOURCES arc_host_test.c
            test_image_out.c
    INCLUDES ${CMAKE_CURRENT_SOURCE_DIR})

# The radial toolkit (cgl_arc) and the watch face (cgl_watch) as **modules**, with no
# application page in the way -- `clock_test` below is the page's own test and asks
# "does the face look like a watch", which is a different question. This one asks the
# module's questions: is the default configuration a working watch, does the calendar
# roll over (leap rules included), is the angle convention the one the clock reads,
# do the two second-hand motions agree at every mark, are the two surfaces *lit* the
# way their design says (brighter in the middle, highlight to the upper left, the
# well dark at the top and bright at the bottom), do the baked default tables agree
# with the shipping baker entry for entry, does the ring gauge map a value to the
# right sweep and lead point -- and the property no screenshot can settle: an
# incrementally damaged frame must be **identical** to a full redraw.
cgl_add_host_test(watch_test
    SOURCES watch_host_test.c)

# ---------------------------------------------------------------------------
# 2. Application integration tests
# ---------------------------------------------------------------------------

# Physics: 20 s of simulation, checks contact cycle and fixed-point overflow.
cgl_add_host_test(logo_test
    SOURCES cgl_phys2d_host_test.c ${DEMO_SRC}
    INCLUDES ${DEMO_INC})

# Bouncing ball + per-page fixed stepping: rate, freeze, bounds, restitution,
# and survival across a logo rebuild.
cgl_add_host_test(bounce_test
    SOURCES bounce_host_test.c ${DEMO_SRC}
    INCLUDES ${DEMO_INC})

# Bullet time: the particle engine and the page that drives it.
#
# Four claims that no screenshot can settle, so they are measured here:
#   1. the engine's storage and the smash page's world are the **same bytes**
#      (the overlay that makes the page cost no extra RAM at all);
#   2. the sine fold, the reciprocal table and CGL_PARTICLES_MUL's truncation;
#   3. the draw order follows the **camera**, so a 90 deg turn reorders a cloud in
#      which not one particle moved -- the case cgl_iso2d's per-step stamp cannot do;
#   4. time really stops: real frames are driven through the whole state machine
#      and the particles are compared byte for byte while the scale is 0, while the
#      camera is required to keep turning.
cgl_add_host_test(bullet_test
    SOURCES bullet_host_test.c ${DEMO_SRC}
    INCLUDES ${DEMO_INC})

# Bullet time snapshots: drives the real page through a whole round and writes PPM/BMP
# frames at the moments that matter (intact Logo, inbound ball, impact, flying debris,
# the freeze, the orbit at each quarter turn, the release). Same idea as render_test,
# for the second animation page; a picture is still the fastest way to see "is the
# Logo on screen, and is the ball actually hitting it".
cgl_add_host_test(bullet_frames
    SOURCES bullet_frames.c
            test_image_out.c
            ${DEMO_SRC}
    INCLUDES ${DEMO_INC}
             ${CMAKE_CURRENT_SOURCE_DIR})

# Watch face snapshots: drives the real clock page through its entrance reveal and
# then through several times of day, a minute rollover and the second hand's comet
# trail, and writes one PPM/BMP per moment. The dial is the first radial drawing in
# the project, so "is it on screen, and does it look like a watch" is a question a
# picture answers faster than any assertion.
cgl_add_host_test(clock_frames
    SOURCES clock_frames.c
            test_image_out.c
            ${DEMO_SRC}
    INCLUDES ${DEMO_INC}
             ${CMAKE_CURRENT_SOURCE_DIR})

# The watch face page, measured rather than photographed: the time base (including
# the calendar's month / leap / year rollovers), the dial's angle convention
# (0 = 3 o'clock, clockwise), that the seconds ring is a stroke that starts at 12,
# that the entrance really assembles the chapter ring, the comet trail, the two
# complications, and the property this page exists to demonstrate -- a covered page
# stops receiving frames but does **not** stop keeping time.
cgl_add_host_test(clock_test
    SOURCES clock_host_test.c
            ${DEMO_SRC}
    INCLUDES ${DEMO_INC})

# The same watch face page with the **other second-hand motion** compiled in: one step
# per second with a whip and an overshoot, instead of the continuous glide
# (`CLOCK_SECOND_MODE = CLOCK_SECOND_TICK`, see App/app_page_clock.h). It is the same
# page and the same test file -- the mode is one switch over one function, and the test
# asserts the shape the switch is supposed to produce (hold, snap, exact marks) while
# every other assertion in the file has to keep passing unchanged.
#
# NOTE: the define is `-DCLOCK_SECOND_MODE=CLOCK_SECOND_TICK` and must stay a single
# token: the app header's `#ifndef` treats "the mode is already chosen from the build"
# as the normal case, so a configure line like
# `cmake -B build/tick -DCLOCK_SECOND_MODE=...` still works, and both builds coexist.
cgl_add_host_test(clock_tick_test
    SOURCES clock_host_test.c
            ${DEMO_SRC}
    INCLUDES ${DEMO_INC}
    DEFINES CLOCK_SECOND_MODE=CLOCK_SECOND_TICK)

# The same page photographed with the tick compiled in: `clock_frames` grows four extra
# snapshots across one snap when the mode is TICK (`#if` in tests/clock_frames.c), which
# is the only way to *look* at a motion whose whole character is the shape of a 100 ms
# curve. The default build of `clock_frames` above stays exactly as it was.
cgl_add_host_test(clock_tick_frames
    SOURCES clock_frames.c
            test_image_out.c
            ${DEMO_SRC}
    INCLUDES ${DEMO_INC}
             ${CMAKE_CURRENT_SOURCE_DIR}
    DEFINES CLOCK_SECOND_MODE=CLOCK_SECOND_TICK)

# Split-flap clock snapshots: the entrance (six cards turning at once), one digit
# turning step by step -- where the fold is a quarter of the way, edge-on, and three
# quarters -- the :09 -> :10 rollover, a whole-display flip, and a still frame at
# 23:59:59. The turn is the first *projection* in this project (a cosine foreshortening
# a glyph), so "does it look like a card turning" is a question for a picture.
cgl_add_host_test(flipclock_frames
    SOURCES flipclock_frames.c
            test_image_out.c
            ${DEMO_SRC}
    INCLUDES ${DEMO_INC}
             ${CMAKE_CURRENT_SOURCE_DIR})

# ... and the same page photographed with 12 hour mode compiled in, which adds one
# evening reading (18:30) with its AM/PM indicator (`#if` in tests/flipclock_frames.c).
# The 24 hour build above stays exactly as it is.
cgl_add_host_test(flipclock_12h_frames
    SOURCES flipclock_frames.c
            test_image_out.c
            ${DEMO_SRC}
    INCLUDES ${DEMO_INC}
             ${CMAKE_CURRENT_SOURCE_DIR}
    DEFINES FLIP_HOUR_MODE=FLIP_HOUR_12)

# The split-flap clock page, measured rather than photographed: the step -> angle ->
# cosine map and its two exact endpoints, the layout against the font it magnifies, the
# reading -> digits mapping, the state machine over real frames (only the digits that
# changed turn, for exactly FLIP_STEPS steps), the property this page exists to
# demonstrate -- a covered page stops stepping but its clock keeps running -- and the
# two properties a hand written flip animation gets wrong: that both ends of the turn
# are pixel for pixel the resting picture, and that one turning digit repaints one
# digit.
cgl_add_host_test(flipclock_test
    SOURCES flipclock_host_test.c
            ${DEMO_SRC}
    INCLUDES ${DEMO_INC})

# The same page with **12 hour mode** compiled in: `FLIP_HOUR_MODE = FLIP_HOUR_12`
# (see App/app_page_flipclock.h) maps 0 -> 12 and shows AM/PM, and the test file asserts
# the 12 hour table instead of 00..23 while every other assertion in it keeps passing
# unchanged. Same idiom as `clock_tick_test` above, and the define has to stay a single
# token for exactly the same reason.
cgl_add_host_test(flipclock_12h_test
    SOURCES flipclock_host_test.c
            ${DEMO_SRC}
    INCLUDES ${DEMO_INC}
    DEFINES FLIP_HOUR_MODE=FLIP_HOUR_12)

# The optional module's four tests.
#
# Three of them (cgl_iso2d_test, ext_smoke_test, ext_example) go through the OPTIONAL
# MODULE TARGET instead of listing cgl_phys2d.c / cgl_iso2d.c, and need no demo include
# path at all, because `cytgl_ext` publishes its own headers: that is the
# difference between "the module's code works" and "the module is usable as a
# module". The fourth (user_storage_test) deliberately compiles its own copy of
# the source, for the reason written next to it below.
#
# They only exist when the module is enabled (`-DCYTGL_BUILD_EXT=ON`). The suite
# deliberately does NOT force the option on by itself (that would make an
# explicit -DCYTGL_BUILD_EXT=OFF a lie), so the skip is reported loudly rather
# than silently shrinking the suite.
if(TARGET cytgl_ext)
    # Isometric projection + depth sorting: formula, occlusion order, 2.5D height.
    cgl_add_host_test(cgl_iso2d_test
        SOURCES cgl_iso2d_host_test.c
        LIBS cytgl_ext)

    # The module linked as a target, with no App/ widget and no demo include path.
    cgl_add_host_test(ext_smoke_test
        SOURCES ext_smoke_test.c
        LIBS cytgl_ext)

    # The gravity ball engine, also through the target and with no framework header
    # in its include graph. `bounce_test` above is the end-to-end one (the page, the
    # widget tree, the unified clock, 482 bodies); this one is the module's own
    # contract -- semi-implicit gravity, decaying energy, self-healing by identity,
    # rejected playgrounds, determinism -- none of which the page test can isolate.
    cgl_add_host_test(cgl_bounce_test
        SOURCES cgl_bounce_host_test.c
        LIBS cytgl_ext)

    # The programmable particle emitter, through the target. It is the one ext test
    # that needs the framework too: its painter half includes <cytgl/cgl_canvas.h>,
    # and `cytgl_ext` links `cytgl` when the framework is in the graph (which it is
    # here), so the engine half is still built and run with no framework header of its
    # own. Writes build/emitter_test.ppm / .bmp.
    cgl_add_host_test(emitter_test
        SOURCES emitter_host_test.c
                test_image_out.c
        INCLUDES ${CMAKE_CURRENT_SOURCE_DIR}
        LIBS cytgl_ext)

    # The caller-storage variant of the physics world. This one CANNOT link
    # `cytgl_ext`: `CGL_PHYS2D_USER_STORAGE=1` changes the layout of `cgl_phys2d_t`
    # (pointers instead of the embedded arrays), so the test has to own a copy of
    # the source compiled in that configuration -- mixing the two layouts in one
    # binary would be undefined behaviour. It is therefore built from the loose
    # source, exactly like the firmware builds the module.
    cgl_add_host_test(user_storage_test
        SOURCES cgl_phys2d_storage_host_test.c
                ${CYTGL_EXT_SRC}/cgl_phys2d.c
        INCLUDES ${CYTGL_EXT_INC}
        DEFINES CGL_PHYS2D_USER_STORAGE=1)

    # The world's own clock (`cgl_phys2d_set_time_scale` / `cgl_phys2d_advance`),
    # through the target, i.e. in the **default** configuration. Byte-for-byte
    # equality with `cgl_phys2d_step()` at real time, the exact `s*F/256` sub-step
    # rate, a frozen world as a byte-identical no-op, and the two optional APIs
    # (constraints and capsules) refusing-with-a-counter where their pools are
    # compiled out.
    cgl_add_host_test(phys2d_time_test
        SOURCES phys2d_time_host_test.c
        LIBS cytgl_ext)

    # Distance constraints (springs). Like `user_storage_test`, this one owns a copy
    # of the module source, because `CGL_PHYS2D_MAX_SPRINGS` is a **compile-time**
    # knob that changes the layout of `cgl_phys2d_t` -- a world with a constraint pool
    # and one without cannot share a binary. The other half of the pair (what happens
    # when the pool is absent) is `phys2d_time_test` above.
    cgl_add_host_test(phys2d_spring_test
        SOURCES phys2d_spring_host_test.c
                ${CYTGL_EXT_SRC}/cgl_phys2d.c
        INCLUDES ${CYTGL_EXT_INC}
        DEFINES CGL_PHYS2D_MAX_SPRINGS=8)

    # Static capsules (barriers). Built exactly like `phys2d_spring_test` and for the
    # same reason (`CGL_PHYS2D_MAX_CAPSULES` is a compile-time pool). After this test
    # the barrier path exists twice in one `ctest` run: here with the pool on, and in
    # `phys2d_time_test` with it compiled out, where the API has to link and refuse.
    cgl_add_host_test(phys2d_capsule_test
        SOURCES phys2d_capsule_host_test.c
                ${CYTGL_EXT_SRC}/cgl_phys2d.c
        INCLUDES ${CYTGL_EXT_INC}
        DEFINES CGL_PHYS2D_MAX_CAPSULES=8)

    # The demonstration pages (`APP_FX_SHOWCASE`): the gallery, the particle/gesture
    # page, the rigid-body page and the submenu that opens them. **This is the only
    # target in the suite that turns that switch on.** The rest drive the older pages,
    # and forcing it on there would change the main menu's row count (a `#if`-derived
    # 4..6 rows) and move recordings that have nothing to do with this round.
    #
    # It compiles its own copies of the two modules for the same reason
    # `phys2d_spring_test` does -- `CGL_PHYS2D_MAX_CAPSULES` / `_SPRINGS` and
    # `CGL_EMITTER_MAX` are compile-time pool sizes, i.e. layout -- and of the pages
    # because they are the thing under test.
    cgl_add_host_test(showcase_test
        SOURCES showcase_host_test.c
                test_image_out.c
                ${CYTGL_EXT_SRC}/cgl_phys2d.c
                ${CYTGL_EXT_SRC}/cgl_emitter.c
                ${CYTGL_EXT_SRC}/cgl_emitter_view.c
                ${CYTGL_DEMO}/App/app_page_showcase.c
                ${CYTGL_DEMO}/App/app_page_gallery.c
                ${CYTGL_DEMO}/App/app_page_fx.c
                ${CYTGL_DEMO}/App/app_page_rigid.c
        INCLUDES ${DEMO_INC} ${CMAKE_CURRENT_SOURCE_DIR}
        DEFINES APP_FX_SHOWCASE=1 CGL_PHYS2D_MAX_CAPSULES=8 CGL_PHYS2D_MAX_SPRINGS=8)

# The image page (app_page_image.c) with `APP_FX_IMAGE=1`: the fifth baked asset set
# turned into a page, and the page turned into assertions. It compiles the page as a
# loose source exactly like the firmware does, so a page that would not build on the
# board fails here first. What it checks is the list of things that go quietly wrong
# in a demo page: the root paints, no widget was dropped (`cgl_widget_children_
# dropped()`), nothing was refused (`cgl_image_rejected()` / `cgl_sprite_rejected()`),
# the sprite's frame count is *derived* from the asset, the tint cycle moves the
# COV8 and MASK1 cards and provably does **not** move the RGB565 stills (asserted on
# pixels, which is the page's whole argument), and the page renders byte-identically
# band by band and in one whole-screen band. Writes build/image_page_0..3.bmp/.ppm.
cgl_add_host_test(image_page_test
        SOURCES image_page_test.c
                test_image_out.c
                ${CYTGL_DEMO}/App/app_page_image.c
        INCLUDES ${DEMO_INC} ${CMAKE_CURRENT_SOURCE_DIR}
        DEFINES APP_FX_IMAGE=1)

    # The frame-cost probe: **not** an assertion, a measurement.
    #
    # It drives the same four demonstration pages as `showcase_test`, through the
    # real navigator and a mock panel that counts the pixels the presenter pushes,
    # and it prints where a frame's time goes (pixels = the panel bus, host ms = the
    # renderer, and a per-painter table for the rasterisers the new pages use).
    #
    # NOTEST for the same reason `anim_frames` is: it always "passes", so registering
    # it would add a row to `ctest` that can only ever be green while telling a
    # reader nothing. See the header of the file for what each table answers and
    # README.zh-CN.md ("帧预算") for the numbers it was last run with.
    cgl_add_host_test(perf_probe
        NOTEST
        SOURCES perf_host_test.c
                ${CYTGL_EXT_SRC}/cgl_phys2d.c
                ${CYTGL_EXT_SRC}/cgl_emitter.c
                ${CYTGL_EXT_SRC}/cgl_emitter_view.c
                ${CYTGL_DEMO}/App/app_page_showcase.c
                ${CYTGL_DEMO}/App/app_page_gallery.c
                ${CYTGL_DEMO}/App/app_page_fx.c
                ${CYTGL_DEMO}/App/app_page_rigid.c
        INCLUDES ${DEMO_INC} ${CMAKE_CURRENT_SOURCE_DIR}
        DEFINES APP_FX_SHOWCASE=1 CGL_PHYS2D_MAX_CAPSULES=8 CGL_PHYS2D_MAX_SPRINGS=8)

    # The module's "hello world" (the CytGL manual, section 15.10): a tiny world, projected and
    # drawn onto a 96x48 character screen in memory, with no framework at all. It
    # links the target here, while the docs give the two-source command line, so
    # the example is proven to work both ways. It is a registered test on purpose:
    # an example that nobody compiles is an example that rots.
    cgl_add_host_test(ext_example
        SOURCES ext_example.c
        LIBS cytgl_ext)
else()
    message(STATUS "CytGL tests: cgl_iso2d_test + ext_smoke_test + cgl_bounce_test + user_storage_test + ext_example + phys2d_time_test + phys2d_spring_test + phys2d_capsule_test + showcase_test SKIPPED "
                   "-- pass -DCYTGL_BUILD_EXT=ON to cover the optional cgl_phys2d/cgl_iso2d/cgl_bounce module")
endif()

# ---------------------------------------------------------------------------
# 3. Rendering snapshot tests (write PPM/BMP frames you can just open)
# ---------------------------------------------------------------------------

cgl_add_host_test(render_test
    SOURCES render_host_test.c
            test_image_out.c
            ${DEMO_SRC}
    INCLUDES ${DEMO_INC}
             ${CYTGL_DEMO}/Devices
             ${CMAKE_CURRENT_SOURCE_DIR})

message(STATUS "CytGL tests: alpha_test page_test widget_test logo_test bounce_test bullet_test cgl_iso2d_test render_test bar_test"
               " arc_test watch_test icon_test list_test clock_test clock_tick_test clock_frames clock_tick_frames"
               " (+ ext_smoke_test, cgl_bounce_test, user_storage_test, ext_example, phys2d_time_test, phys2d_spring_test, phys2d_capsule_test, showcase_test when CYTGL_BUILD_EXT=ON)")

# ---------------------------------------------------------------------------
# 4. The GIF frame recorder (built, deliberately not a CTest test)
# ---------------------------------------------------------------------------
# `anim_frames` is the input side of `tools/ppm2gif.py`: it drives the same real
# pages as `bullet_frames` / `clock_frames`, but records **every** frame of a scene
# at the firmware cadence, because that -- not the milestone snapshots -- is what an
# animated GIF is made of. The scenes (`menu`, `trans`, `clock`, `smash`, `bullet`,
# `overlay`) and the manifest it writes next to the frames are documented at the top
# of `anim_frames.c`.
#
# It is built by the same helper as the tests but registered with nothing, so
# `ctest` stays a suite of assertions while `tools/make_gifs.ps1` gets an executable
# to run:
#
#     tools/make_gifs.ps1                 # build + record + encode every scene
#     build/host/anim_frames.exe bullet build/host/gifs/bullet
#     python tools/ppm2gif.py build/host/gifs/bullet -o bullet.gif
cgl_add_host_test(anim_frames
    NOTEST
    SOURCES anim_frames.c
            test_image_out.c
            ${DEMO_SRC}
    INCLUDES ${DEMO_INC}
             ${CMAKE_CURRENT_SOURCE_DIR})
