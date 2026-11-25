// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    emitter_host_test.c
  * @brief   Spec of the programmable particle emitter (src/ext/cgl_emitter.c and
  *          cgl_emitter_view.c).
  *
  *  A particle effect is the most forgiving thing in the world to look at: a spawn
  *  shape that is a point instead of a rectangle, a rate that is 3 % low, a colour
  *  ramp that goes through a colour nobody asked for, a bounce that comes out on the
  *  wrong side of the floor -- all of them "look like particles". So nothing here is
  *  judged by eye. What is measured:
  *
  *   1. **The rate is exact, including the fractional ones.** 256/256 must spawn
  *      exactly one particle per step and 64/256 exactly one every four -- asserted
  *      as an equality over 16 steps, not as a range, because the whole reason the
  *      accumulator exists is that "roughly one every three or four" is a visible
  *      flicker.
  *   2. **The lifetime is exact.** `life_min == life_max == 5` means five steps of
  *      life and death on the sixth, and the ramp argument reaches **255** on the
  *      last one -- not 254, which is what the denominator `span` instead of
  *      `span - 1` gives and which turns every fade-out into "fades to 1 % and then
  *      pops".
  *   3. **The cone is a cone.** With `cone == 0` and a cardinal direction, the
  *      off-axis velocity is **exactly zero** and the on-axis one is exactly the
  *      speed (this is what the `int16_t` sine table buys); with a wide cone both
  *      signs appear on both axes.
  *   4. **The ramp interpolates per channel.** Red -> blue at the midpoint must keep
  *      a green channel of **zero**. Interpolating the packed RGB565 word instead
  *      gives green = 32, which is the same borrow-across-fields failure the box
  *      blur's packed average had, and this assertion has no tolerance at all.
  *   5. **A bounce leaves the particle on the side it came from.** The floor is
  *      placed so that the nearest face is the *far* one at the moment of entry --
  *      i.e. the case where the obvious "reflect about the nearest face" rule ejects
  *      the particle downwards, through the floor. The test asserts the side, not the
  *      formula.
  *   6. **A trigger fires once per particle**, not once per step it is inside; an
  *      `IGNORE` answer is the one that means "ask me again".
  *   7. **Every silent failure has a number**: a full pool, a refused descriptor, a
  *      refused ramp stop, a culled particle.
  *   8. **The painter honours the band margin** (a dot whose centre is one row above
  *      the band is still drawn, or every band edge shows a seam) and **skips a fully
  *      transparent particle** (which is what makes an end stop of alpha 0 a real
  *      fade-out).
  *
  *  The last step composes a gallery -- a fire, a smoke plume, a fountain of sparks
  *  bouncing on a floor and a press ripple -- band by band, exactly the way
  *  cgl_display_present() drives a widget, and writes
  *  build/emitter_test.ppm / .bmp.
  *
  *  Build & run
  *  -----------
  *      cmake -B build/host -DCYTGL_BUILD_TESTS=ON -DCYTGL_BUILD_EXT=ON
  *      cmake --build build/host
  *      ctest --test-dir build/host -R emitter_test --output-on-failure
  ******************************************************************************
  */
#include <stdio.h>

#include <cytgl/cgl_types.h>
#include <cytgl/cytgl_config.h>

#include <ext/cgl_emitter_view.h>

#include "test_image_out.h"

#define FB_W CGL_CFG_SCREEN_W
#define FB_H CGL_CFG_SCREEN_H
#define BAND CGL_CFG_BAND_H

#define PX(x, y) s_fb[((int32_t)(y) * (int32_t)FB_W) + (int32_t)(x)]

#define C_BG CGL_RGB565(10, 12, 18)
#define C_WHITE CGL_RGB565(255, 255, 255)
#define C_RED CGL_RGB565(255, 0, 0)
#define C_BLUE CGL_RGB565(0, 0, 255)

static cgl_color_t s_fb[FB_W * FB_H];
static cgl_canvas_t s_canvas;

static int s_fails = 0;

#define CHECK(cond, ...)                                \
    do                                                  \
    {                                                   \
        if (!(cond))                                    \
        {                                               \
            s_fails++;                                  \
            printf("  FAIL: ");                         \
            printf(__VA_ARGS__);                        \
            printf("   [%s:%d]\n", __FILE__, __LINE__); \
        }                                               \
    } while (0)

/* -------------------------------------------------------------------------- */
/* harness                                                                    */
/* -------------------------------------------------------------------------- */

static void fb_fill(cgl_color_t c)
{
    int32_t i;

    for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
    {
        s_fb[i] = c;
    }
}

static void canvas_full(void)
{
    cgl_canvas_init(&s_canvas, s_fb, (int16_t)FB_W, (int16_t)FB_H, 0);
    cgl_canvas_set_clip(&s_canvas, cgl_rect_wh(0, 0, (int16_t)FB_W, (int16_t)FB_H));
}

static void canvas_band(int16_t y, int16_t h)
{
    cgl_canvas_init(&s_canvas, &s_fb[(int32_t)y * (int32_t)FB_W], (int16_t)FB_W, h, y);
    cgl_canvas_set_clip(&s_canvas, cgl_rect(0, y, (int16_t)(FB_W - 1), (int16_t)(y + h - 1)));
}

static int green(cgl_color_t c)
{
    return (int)((c >> 5) & 0x3Fu);
}

static int red(cgl_color_t c)
{
    return (int)((c >> 11) & 0x1Fu);
}

static int blue(cgl_color_t c)
{
    return (int)(c & 0x1Fu);
}

/* One emitter and the descriptor the test is currently building. */
static cgl_emitter_storage_t s_store;
static cgl_emitter_t *s_em;
static cgl_emitter_desc_t s_d;

/**
 * A fresh emitter starting from the reference preset, with the **source off** so
 * that a test which is not about the rate spawns only through
 * `cgl_emitter_emit()`. Starting from the preset rather than from zero is not
 * convenience: an all-zero descriptor is invalid (see the header) and a test that
 * began there would be measuring the rejection path by accident.
 */
static void em_begin(void)
{
    s_em = cgl_emitter_init(&s_store, (uint32_t)sizeof(s_store));
    CHECK(s_em != NULL, "init must accept correctly sized storage");
    cgl_emitter_desc_default(&s_d);
    s_d.rate_q8 = 0u;
    CHECK(cgl_emitter_set_desc(s_em, &s_d), "the reference preset must validate");
    cgl_emitter_clear_bounds(s_em);
    cgl_emitter_clear_collider(s_em);
}

/** Apply `s_d` (the descriptor the test has been editing). */
static void em_apply(void)
{
    CHECK(cgl_emitter_set_desc(s_em, &s_d), "this descriptor was meant to be valid");
}

/**
 * A two stop ramp **inside `s_d`**, for the tests that build a whole descriptor and
 * then apply it. It is not `cgl_emitter_set_ramp2()`, which writes into the live
 * emitter: mixing the two means the next `em_apply()` puts the old ramp back, and
 * the test then measures the preset instead of the ramp it just asked for.
 */
static void em_desc_ramp2(uint16_t c0, uint16_t a0, uint16_t c1, uint16_t a1)
{
    s_d.stop_count = 2u;
    s_d.stop[0].t = 0u;
    s_d.stop[0].color = c0;
    s_d.stop[0].alpha_q8 = a0;
    s_d.stop[1].t = 255u;
    s_d.stop[1].color = c1;
    s_d.stop[1].alpha_q8 = a1;
}

/**
 * Configure a one particle emitter at `(x_px, y_px)` flying along `a` at
 * `speed_q4`, **without spawning yet**.
 *
 * The split from `em_single()` exists for the collision tests: a particle's `tag` is
 * written into it at birth, and `em_begin()` clears the collider, so anything that
 * has to be true of the particle or of the world at the moment it is born has to be
 * set between this call and the spawn. Doing it the other way round is what a test
 * measures by accident -- and did, here: the first version set the tag after the
 * spawn and then asserted on it, which passed the "the callback ran" check and failed
 * the "and it knows which emitter" one.
 */
static void em_setup(int32_t x_px, int32_t y_px, uint8_t a, int32_t speed_q4)
{
    em_begin();
    s_d.shape = CGL_EMITTER_SHAPE_POINT;
    s_d.ox_q4 = CGL_EMITTER_PX(x_px);
    s_d.oy_q4 = CGL_EMITTER_PX(y_px);
    s_d.dir_a = a;
    s_d.cone_a = 0u;
    s_d.vmin_q4 = (int16_t)speed_q4;
    s_d.vmax_q4 = (int16_t)speed_q4;
    s_d.ax_q4 = 0;
    s_d.ay_q4 = 0;
    s_d.turb_q4 = 0;
    s_d.drag_shift = 0u;
    s_d.life_min = 100u;
    s_d.life_max = 100u;
    em_apply();
}

/** `em_setup()` and then one spawn: the common case. */
static void em_single(int32_t x_px, int32_t y_px, uint8_t a, int32_t speed_q4)
{
    em_setup(x_px, y_px, a, speed_q4);
    CHECK(cgl_emitter_emit(s_em, 1u) == 1u, "one explicit spawn must succeed");
}

/** The first live particle index, or 0xFFFF. */
static uint16_t em_first_alive(void)
{
    uint16_t i;

    for (i = 0u; i < (uint16_t)CGL_EMITTER_MAX; i++)
    {
        if (cgl_emitter_life(s_em, i) != 0u)
        {
            return i;
        }
    }
    return 0xFFFFu;
}

/* -------------------------------------------------------------------------- */
/* 1. init, the storage gate, reset                                           */
/* -------------------------------------------------------------------------- */

static void test_init(void)
{
    cgl_emitter_storage_t store;
    uint32_t before;

    CHECK(cgl_emitter_init(NULL, 4096u) == NULL, "a NULL storage must be refused");
    CHECK(cgl_emitter_init(&store, (uint32_t)sizeof(store) - 1u) == NULL,
          "a storage one byte short must be refused, not overrun");
    CHECK(cgl_emitter_init(&store, (uint32_t)sizeof(store)) != NULL,
          "the documented size must be accepted");

    em_begin();
    CHECK(cgl_emitter_capacity(s_em) == (uint16_t)CGL_EMITTER_MAX, "capacity is the pool size");
    CHECK(cgl_emitter_active(s_em) == 0u, "a fresh emitter is empty");
    CHECK(cgl_emitter_steps(s_em) == 0u, "a fresh emitter has run no steps");
    CHECK(cgl_emitter_get_desc(s_em) != NULL, "the descriptor is always readable");
    CHECK(cgl_emitter_get_desc(s_em)->draw == CGL_EMITTER_DRAW_DOT,
          "the reference preset draws dots");

    /* Stepping an empty emitter with the source off must not invent anything. */
    cgl_emitter_step(s_em);
    CHECK(cgl_emitter_active(s_em) == 0u, "an off source with an empty pool stays empty");

    /* A reset clears the pool but keeps the descriptor and the counters. */
    s_d.rate_q8 = 256u;
    em_apply();
    cgl_emitter_step(s_em);
    CHECK(cgl_emitter_active(s_em) == 1u, "one step at 256/256 spawns one");
    before = cgl_emitter_spawned(s_em);
    cgl_emitter_reset(s_em);
    CHECK(cgl_emitter_active(s_em) == 0u, "reset empties the pool");
    CHECK(cgl_emitter_spawned(s_em) == before, "reset keeps the counters (they are monotone)");
    CHECK(cgl_emitter_get_desc(s_em)->rate_q8 == 256u, "reset keeps the descriptor");
}

/* -------------------------------------------------------------------------- */
/* 2. the rate                                                                */
/* -------------------------------------------------------------------------- */

static void test_rate(void)
{
    int i;

    /* 256/256 = one per step, exactly. */
    em_begin();
    s_d.rate_q8 = 256u;
    s_d.life_min = 200u;
    s_d.life_max = 200u;
    em_apply();
    for (i = 0; i < 100; i++)
    {
        cgl_emitter_step(s_em);
    }
    CHECK(cgl_emitter_spawned(s_em) == 100u, "256/256 over 100 steps spawns exactly 100 (got %lu)",
          (unsigned long)cgl_emitter_spawned(s_em));
    CHECK(cgl_emitter_active(s_em) == 100u, "none of them died (life 200)");
    CHECK(cgl_emitter_dropped(s_em) == 0u, "the pool holds 100");

    /* 64/256 = one every four steps, exactly -- including the phases. */
    em_begin();
    s_d.rate_q8 = 64u;
    s_d.life_min = 50u;
    s_d.life_max = 50u;
    em_apply();
    cgl_emitter_step(s_em);
    CHECK(cgl_emitter_spawned(s_em) == 0u, "64/256 spawns nothing on step 1");
    cgl_emitter_step(s_em);
    CHECK(cgl_emitter_spawned(s_em) == 0u, "or on step 2");
    cgl_emitter_step(s_em);
    CHECK(cgl_emitter_spawned(s_em) == 0u, "or on step 3");
    cgl_emitter_step(s_em);
    CHECK(cgl_emitter_spawned(s_em) == 1u, "the FOURTH step carries it over (got %lu)",
          (unsigned long)cgl_emitter_spawned(s_em));
    for (i = 0; i < 12; i++)
    {
        cgl_emitter_step(s_em);
    }
    CHECK(cgl_emitter_spawned(s_em) == 4u, "16 steps at 64/256 is exactly 4 (got %lu)",
          (unsigned long)cgl_emitter_spawned(s_em));

    /* A rate of 0 means the source is off, not that the emitter is off. */
    em_begin();
    s_d.rate_q8 = 0u;
    em_apply();
    CHECK(cgl_emitter_emit(s_em, 3u) == 3u, "an explicit burst still works with the rate at 0");
    for (i = 0; i < 5; i++)
    {
        cgl_emitter_step(s_em);
    }
    CHECK(cgl_emitter_spawned(s_em) == 3u, "the rate stayed quiet");
    CHECK(cgl_emitter_active(s_em) == 3u, "and the burst is still alive");

    /* A full pool drops, and counts what it dropped. */
    em_begin();
    s_d.rate_q8 = 256u;
    s_d.life_min = 255u;
    s_d.life_max = 255u;
    em_apply();
    for (i = 0; i < (int)CGL_EMITTER_MAX + 10; i++)
    {
        cgl_emitter_step(s_em);
    }
    CHECK(cgl_emitter_active(s_em) == (uint16_t)CGL_EMITTER_MAX, "the pool is exactly full");
    CHECK(cgl_emitter_dropped(s_em) == 10u, "10 spawns were refused (got %lu)",
          (unsigned long)cgl_emitter_dropped(s_em));
    CHECK(cgl_emitter_spawned(s_em) == (uint32_t)CGL_EMITTER_MAX, "and exactly the pool was born");
}

/* -------------------------------------------------------------------------- */
/* 3. the spawn shape and the cone                                            */
/* -------------------------------------------------------------------------- */

static void test_spawn(void)
{
    int32_t x0 = CGL_EMITTER_PX(100);
    int32_t y0 = CGL_EMITTER_PX(60);
    uint16_t count;
    uint16_t i;

    /* POINT: every particle is exactly on the origin. */
    em_begin();
    s_d.shape = CGL_EMITTER_SHAPE_POINT;
    s_d.ox_q4 = x0;
    s_d.oy_q4 = y0;
    em_apply();
    count = cgl_emitter_emit(s_em, 40u);
    CHECK(count == 40u, "40 spawns");
    for (i = 0u; i < 40u; i++)
    {
        if (cgl_emitter_pos_q4(s_em, i, 0) != (int16_t)x0 ||
            cgl_emitter_pos_q4(s_em, i, 1) != (int16_t)y0)
        {
            CHECK(0, "a POINT emitter must spawn exactly on the origin (particle %u)", i);
            break;
        }
    }

    /* RECT: inside the half extents, and using both sides of them. */
    em_begin();
    s_d.shape = CGL_EMITTER_SHAPE_RECT;
    s_d.ox_q4 = x0;
    s_d.oy_q4 = y0;
    s_d.shape_w_q4 = CGL_EMITTER_PX(8);
    s_d.shape_h_q4 = CGL_EMITTER_PX(2);
    em_apply();
    (void)cgl_emitter_emit(s_em, 60u);
    {
        int left = 0;
        int right = 0;
        int up = 0;
        int down = 0;

        for (i = 0u; i < 60u; i++)
        {
            const int32_t dx = (int32_t)cgl_emitter_pos_q4(s_em, i, 0) - x0;
            const int32_t dy = (int32_t)cgl_emitter_pos_q4(s_em, i, 1) - y0;

            if ((dx < -CGL_EMITTER_PX(8)) || (dx > CGL_EMITTER_PX(8)) ||
                (dy < -CGL_EMITTER_PX(2)) || (dy > CGL_EMITTER_PX(2)))
            {
                CHECK(0, "a RECT spawn left its box (%d, %d)", (int)dx, (int)dy);
                break;
            }
            left += (dx < 0);
            right += (dx > 0);
            up += (dy < 0);
            down += (dy > 0);
        }
        CHECK(left > 0 && right > 0, "the rect must use both horizontal halves (%d/%d)", left, right);
        CHECK(up > 0 && down > 0, "the rect must use both vertical halves (%d/%d)", up, down);
    }

    /* DISC: inside the radius, round-ish, and concentrated away from a single
       point (the `r * u` mistake puts everything at the centre). */
    em_begin();
    s_d.shape = CGL_EMITTER_SHAPE_DISC;
    s_d.ox_q4 = x0;
    s_d.oy_q4 = y0;
    s_d.shape_w_q4 = CGL_EMITTER_PX(20);
    em_apply();
    (void)cgl_emitter_emit(s_em, 80u);
    {
        int far = 0;

        for (i = 0u; i < 80u; i++)
        {
            const int32_t dx = (int32_t)cgl_emitter_pos_q4(s_em, i, 0) - x0;
            const int32_t dy = (int32_t)cgl_emitter_pos_q4(s_em, i, 1) - y0;
            const int32_t r = CGL_EMITTER_PX(20);

            if (((dx * dx) + (dy * dy)) > (r * r))
            {
                CHECK(0, "a DISC spawn left the disc (%d, %d)", (int)dx, (int)dy);
                break;
            }
            if (((dx * dx) + (dy * dy)) > ((r * r) / 4))
            {
                far++;
            }
        }
        CHECK(far > 25, "a DISC spawn must fill the disc, not cluster at the centre (%d of 80)", far);
    }

    /* A cone of 0 along an axis is exact. This is the `int16_t` sine table: with a
       uint8_t one, sin(90 deg) is 255 and `vx == speed` would be false. */
    em_single(50, 50, 0u, 96); /* right */
    CHECK(cgl_emitter_vel_q4(s_em, em_first_alive(), 0) == 96,
          "a beam along +x must have vx == the speed exactly (%d)",
          (int)cgl_emitter_vel_q4(s_em, em_first_alive(), 0));
    CHECK(cgl_emitter_vel_q4(s_em, em_first_alive(), 1) == 0, "and vy == 0 exactly");

    em_single(50, 50, CGL_EMITTER_UP, 96); /* up */
    CHECK(cgl_emitter_vel_q4(s_em, em_first_alive(), 1) == -96,
          "up is -y in screen space (%d)", (int)cgl_emitter_vel_q4(s_em, em_first_alive(), 1));
    CHECK(cgl_emitter_vel_q4(s_em, em_first_alive(), 0) == 0, "and vx == 0 exactly");

    /* A wide cone covers both signs on both axes. */
    em_begin();
    s_d.dir_a = 0u;
    s_d.cone_a = 128u;
    s_d.vmin_q4 = 64;
    s_d.vmax_q4 = 64;
    em_apply();
    (void)cgl_emitter_emit(s_em, 80u);
    {
        int vxpos = 0;
        int vxneg = 0;
        int vypos = 0;
        int vyneg = 0;

        for (i = 0u; i < 80u; i++)
        {
            vxpos += (cgl_emitter_vel_q4(s_em, i, 0) > 0);
            vxneg += (cgl_emitter_vel_q4(s_em, i, 0) < 0);
            vypos += (cgl_emitter_vel_q4(s_em, i, 1) > 0);
            vyneg += (cgl_emitter_vel_q4(s_em, i, 1) < 0);
        }
        CHECK(vxpos > 10 && vxneg > 10, "a half turn cone must cover +x and -x (%d/%d)", vxpos, vxneg);
        CHECK(vypos > 10 && vyneg > 10, "and +y and -y (%d/%d)", vypos, vyneg);
    }

    /* The turbulence is symmetric about zero, which is what stops the whole cloud
       drifting. Tested behaviourally -- the per-particle acceleration is not a
       readout a page needs, so there is no accessor for it -- by launching with NO
       speed at all: after one step the velocity *is* the acceleration, so its signs
       and its mean can be read straight off. A one-sided `rand(0, j)` (the mistake
       `cgl_particles` shipped once, where all 500 particles flew at the viewer)
       shows up here as a mean the size of the jitter and no negative values at all. */
    em_begin();
    s_d.ax_q4 = 0;
    s_d.ay_q4 = 0;
    s_d.turb_q4 = 64;
    s_d.vmin_q4 = 0;
    s_d.vmax_q4 = 0;
    s_d.life_min = 50u;
    s_d.life_max = 50u;
    em_apply();
    CHECK(cgl_emitter_emit(s_em, 100u) == 100u, "100 spawns");
    cgl_emitter_step(s_em);
    {
        int32_t sum_x = 0;
        int32_t sum_y = 0;
        int pos_x = 0;
        int neg_x = 0;
        int pos_y = 0;
        int neg_y = 0;

        for (i = 0u; i < 100u; i++)
        {
            const int32_t vx = (int32_t)cgl_emitter_vel_q4(s_em, i, 0);
            const int32_t vy = (int32_t)cgl_emitter_vel_q4(s_em, i, 1);

            sum_x += vx;
            sum_y += vy;
            pos_x += (vx > 0);
            neg_x += (vx < 0);
            pos_y += (vy > 0);
            neg_y += (vy < 0);
        }
        CHECK(pos_x > 20 && neg_x > 20, "the turbulence covers both x signs (%d/%d)", pos_x, neg_x);
        CHECK(pos_y > 20 && neg_y > 20, "and both y signs (%d/%d)", pos_y, neg_y);
        /* 100 draws of +-64: the sum of the means is bounded well inside the jitter,
           while a one-sided bias would put |sum| at ~3200. */
        CHECK((sum_x > -600) && (sum_x < 600), "and it does not bias x (sum %d)", (int)sum_x);
        CHECK((sum_y > -600) && (sum_y < 600), "nor y (sum %d)", (int)sum_y);
    }
}

/* -------------------------------------------------------------------------- */
/* 4. lifetime, and the ramp's argument                                       */
/* -------------------------------------------------------------------------- */

static void test_life(void)
{
    uint16_t idx;
    int step;
    uint8_t expect[5] = {0u, 63u, 127u, 191u, 255u};

    em_begin();
    s_d.life_min = 5u;
    s_d.life_max = 5u;
    em_apply();
    CHECK(cgl_emitter_emit(s_em, 1u) == 1u, "one spawn");
    idx = em_first_alive();
    CHECK(cgl_emitter_life(s_em, idx) == 5u, "born with the full span");
    CHECK(cgl_emitter_progress_q8(&s_em->particle[idx]) == 0u, "born at progress 0");

    for (step = 0; step < 5; step++)
    {
        const uint8_t got = cgl_emitter_progress_q8(&s_em->particle[idx]);

        CHECK(got == expect[step], "step %d: progress %u, want %u", step, (unsigned)got,
              (unsigned)expect[step]);
        CHECK(cgl_emitter_life(s_em, idx) == (uint8_t)(5 - step), "step %d: life %u", step,
              (unsigned)cgl_emitter_life(s_em, idx));
        cgl_emitter_step(s_em);
    }

    /* Five steps of life, dead on the sixth, and the death is counted. */
    CHECK(cgl_emitter_life(s_em, idx) == 0u, "dead after exactly 5 steps");
    CHECK(cgl_emitter_active(s_em) == 0u, "and not counted as alive");
    CHECK(cgl_emitter_died(s_em) == 1u, "and counted as died");

    /* The last live step reaches the ramp's end exactly, which is the whole point of
       the `span - 1` denominator: with `span` the last value would be 204 and a
       fade-to-zero ramp would die 20 % opaque. */
    CHECK(expect[4] == 255u, "the last live step is progress 255");
}

/* -------------------------------------------------------------------------- */
/* 5. drag and gravity                                                        */
/* -------------------------------------------------------------------------- */

static void test_forces(void)
{
    int step;
    int16_t v_prev;
    uint16_t idx;

    /* Gravity: with acceleration 1 and no drag, vy increases by exactly 1 per step. */
    em_begin();
    s_d.ay_q4 = 1;
    s_d.drag_shift = 0u;
    em_apply();
    (void)cgl_emitter_emit(s_em, 1u);
    idx = em_first_alive();
    v_prev = cgl_emitter_vel_q4(s_em, idx, 1);
    for (step = 0; step < 20; step++)
    {
        cgl_emitter_step(s_em);
        CHECK(cgl_emitter_vel_q4(s_em, idx, 1) == (int16_t)(v_prev + 1),
              "gravity adds exactly 1 per step (%d -> %d)", (int)v_prev,
              (int)cgl_emitter_vel_q4(s_em, idx, 1));
        v_prev = cgl_emitter_vel_q4(s_em, idx, 1);
    }

    /* Drag: the magnitude strictly decreases, and never changes sign. */
    em_single(50, 50, 0u, 256); /* 16 px per step along +x */
    s_d.drag_shift = 4u;        /* em_single left `s_d` as the single particle descriptor */
    em_apply();
    v_prev = cgl_emitter_vel_q4(s_em, em_first_alive(), 0);
    for (step = 0; step < 40; step++)
    {
        const int16_t v = cgl_emitter_vel_q4(s_em, em_first_alive(), 0);

        CHECK(v > 0, "drag must never flip the sign of the velocity (step %d: %d)", step, (int)v);
        if (step > 0)
        {
            CHECK(v < v_prev, "drag must shrink the magnitude (step %d: %d -> %d)", step,
                  (int)v_prev, (int)v);
        }
        v_prev = v;
        cgl_emitter_step(s_em);
    }
    CHECK(v_prev < 256, "and it must actually have shrunk (%d)", (int)v_prev);
}

/* -------------------------------------------------------------------------- */
/* 6. the cull box                                                            */
/* -------------------------------------------------------------------------- */

static void test_bounds(void)
{
    int step;

    /* No bounds: the particle flies until it ages out. */
    em_single(50, 50, 0u, 256);
    for (step = 0; step < 10; step++)
    {
        cgl_emitter_step(s_em);
    }
    CHECK(cgl_emitter_active(s_em) == 1u, "without bounds a particle lives its whole life");
    CHECK(cgl_emitter_pos_q4(s_em, em_first_alive(), 0) > CGL_EMITTER_PX(200),
          "and it really is 160 px along by now (%d)", (int)cgl_emitter_pos_q4(s_em, em_first_alive(), 0));

    /* With bounds: it dies when it leaves, and the death is counted. */
    em_single(50, 50, 0u, 256);
    /* A box the particle can actually leave: at 16 px a step it is past x = 100 after
       four steps. (Culling to the whole panel would be a no-op for a particle that
       never leaves the panel -- which is what the first version of this test did, and
       it asserted a death that could not happen.) */
    cgl_emitter_set_bounds(s_em, cgl_emitter_box_wh(0, 0, 100, 100));
    for (step = 0; step < 10; step++)
    {
        cgl_emitter_step(s_em);
    }
    CHECK(cgl_emitter_active(s_em) == 0u, "a particle that leaves the bounds is reaped");
    CHECK(cgl_emitter_died(s_em) == 1u, "and counted as died");
}

/* -------------------------------------------------------------------------- */
/* 7. the solid collider: the entry-face rule                                 */
/* -------------------------------------------------------------------------- */

static void test_solid_bounce(void)
{
    int step;
    int bounces = 0;

    /* A floor plank from y = 100 to 107 px (8 px = 128 Q12.4), and a particle that
       lands with its centre 64 units inside and moving down at 6 px/step.

       It is placed so that the **nearest** face at the moment of entry is the BOTTOM
       one (penetration 64 from the top, 63 from the bottom). "Reflect about the
       nearest face" therefore ejects it downwards, through the plank, and leaves it
       shivering underneath -- the particle ends the step at y = 1728 and moving up.
       Choosing the face from the direction of travel puts it back on the side it came
       from, at y = 1599 and moving up.

       The assertion is the side, not the formula. */
    em_single(160, 98, CGL_EMITTER_DOWN, 96); /* y = 98 px -> 1568 Q12.4 */
    cgl_emitter_set_collider(s_em, cgl_emitter_box_wh(0, 100, (int32_t)FB_W, 8),
                             CGL_EMITTER_COLLIDER_SOLID, 256u);

    for (step = 0; step < 20; step++)
    {
        cgl_emitter_step(s_em);
        if (cgl_emitter_collisions(s_em) > (uint32_t)bounces)
        {
            bounces = (int)cgl_emitter_collisions(s_em);
            break;
        }
    }

    CHECK(bounces == 1, "the particle must have hit the floor once (got %d)", bounces);
    CHECK(cgl_emitter_pos_q4(s_em, em_first_alive(), 1) == (int16_t)(CGL_EMITTER_PX(100) - 1),
          "a bounce must leave the particle ABOVE the floor, not through it (y = %d, want %d)",
          (int)cgl_emitter_pos_q4(s_em, em_first_alive(), 1), (int)(CGL_EMITTER_PX(100) - 1));
    CHECK(cgl_emitter_vel_q4(s_em, em_first_alive(), 1) == -96,
          "and it must come back at the incoming speed (vy = %d)",
          (int)cgl_emitter_vel_q4(s_em, em_first_alive(), 1));

    /* Restitution 0 is a dead stop: the velocity is gone and the particle is pinned
       (RESTING), which is what stops a spark shivering on a carpet forever. */
    em_single(160, 98, CGL_EMITTER_DOWN, 96);
    cgl_emitter_set_collider(s_em, cgl_emitter_box_wh(0, 100, (int32_t)FB_W, 8),
                             CGL_EMITTER_COLLIDER_SOLID, 0u);
    for (step = 0; step < 20; step++)
    {
        cgl_emitter_step(s_em);
    }
    {
        const uint16_t idx = em_first_alive();

        CHECK(cgl_emitter_collisions(s_em) == 1u, "it must not bounce again (got %lu)",
              (unsigned long)cgl_emitter_collisions(s_em));
        CHECK(cgl_emitter_vel_q4(s_em, idx, 1) == 0, "a dead stop has no velocity");
        CHECK((cgl_emitter_flags(s_em, idx) & (uint8_t)CGL_EMITTER_PF_RESTING) != 0u,
              "and it is marked as resting");
        CHECK(cgl_emitter_pos_q4(s_em, idx, 1) == (int16_t)(CGL_EMITTER_PX(100) - 1),
              "pinned on the surface");
    }

    /* Restitution 128: the bounce decays, and the particle settles rather than
       shivering. This is the CGL_EMITTER_SETTLE_Q4 threshold doing its job. */
    em_setup(160, 60, CGL_EMITTER_DOWN, 100);
    s_d.ay_q4 = 2;         /* gravity, so it comes back down and bounces again */
    s_d.life_min = 255u;   /* and a life long enough for the bounces to decay */
    s_d.life_max = 255u;
    em_apply();
    cgl_emitter_set_collider(s_em, cgl_emitter_box_wh(0, 100, (int32_t)FB_W, 8),
                             CGL_EMITTER_COLLIDER_SOLID, 128u);
    CHECK(cgl_emitter_emit(s_em, 1u) == 1u, "one spawn");
    for (step = 0; step < 140; step++)
    {
        cgl_emitter_step(s_em);
    }
    {
        const uint16_t idx = em_first_alive();

        CHECK(cgl_emitter_collisions(s_em) > 1u && cgl_emitter_collisions(s_em) < 20u,
              "a decaying bounce touches down a few times (%lu)",
              (unsigned long)cgl_emitter_collisions(s_em));
        if (idx != 0xFFFFu)
        {
            CHECK(cgl_emitter_vel_q4(s_em, idx, 1) == 0, "and finally settles to rest");
            CHECK((cgl_emitter_flags(s_em, idx) & (uint8_t)CGL_EMITTER_PF_RESTING) != 0u,
                  "with the resting flag set");
        }
    }
}

/* -------------------------------------------------------------------------- */
/* 8. the trigger collider and the callback                                   */
/* -------------------------------------------------------------------------- */

/** The callback's bookkeeping, reset and armed by `em_trigger_setup()`. */
static int s_cb_calls = 0;
static uint8_t s_cb_last_tag = 0u;
static uint8_t s_cb_action = CGL_EMITTER_HIT_BOUNCE;
static uint8_t s_cb_only_tag = 0xFFu;

static uint8_t test_cb(void *ctx, cgl_emitter_particle_t *p, uint8_t tag)
{
    (void)ctx;
    (void)p;
    s_cb_calls++;
    s_cb_last_tag = tag;
    if ((s_cb_only_tag != 0xFFu) && (tag != s_cb_only_tag))
    {
        return CGL_EMITTER_HIT_IGNORE;
    }
    return s_cb_action;
}

/**
 * A particle flying down at 8 px a step through a trigger region at x 100..139,
 * y 60..79, with the tag, the region and the callback all in place **before** the
 * spawn (see the note on `em_setup()`).
 */
static void em_trigger_setup(uint8_t tag, uint8_t action, uint8_t only_tag)
{
    em_setup(120, 40, CGL_EMITTER_DOWN, 128);
    cgl_emitter_set_tag(s_em, tag);
    cgl_emitter_set_collider(s_em, cgl_emitter_box_wh(100, 60, 40, 20),
                             CGL_EMITTER_COLLIDER_TRIGGER, 0u);
    s_cb_calls = 0;
    s_cb_last_tag = 0u;
    s_cb_action = action;
    s_cb_only_tag = only_tag;
    cgl_emitter_set_collide_cb(s_em, test_cb, NULL);
    CHECK(cgl_emitter_emit(s_em, 1u) == 1u, "one spawn");
}

static void test_trigger(void)
{
    int step;

    /* BOUNCE means "I acted on it, do not ask me again", so a trigger fires **once per
       particle** even though the particle is inside the region for several steps. */
    em_trigger_setup(7u, CGL_EMITTER_HIT_BOUNCE, 0xFFu);
    for (step = 0; step < 20; step++)
    {
        cgl_emitter_step(s_em);
    }
    CHECK(s_cb_calls == 1, "a trigger fires once per particle, not once per step (got %d)", s_cb_calls);
    CHECK(s_cb_last_tag == 7u, "and it is told which emitter the particle came from (tag %u)",
          (unsigned)s_cb_last_tag);
    CHECK(cgl_emitter_collisions(s_em) == 1u, "the entry is counted once");
    CHECK(cgl_emitter_pos_q4(s_em, em_first_alive(), 1) > CGL_EMITTER_PX(80),
          "a TRIGGER does not move the particle: it kept falling through");

    /* IGNORE is the one answer that means "ask me again", which is what a continuous
       field wants. */
    em_trigger_setup(0u, CGL_EMITTER_HIT_IGNORE, 0xFFu);
    for (step = 0; step < 20; step++)
    {
        cgl_emitter_step(s_em);
    }
    CHECK(s_cb_calls > 1, "an IGNORE answer keeps reporting while inside (got %d calls)", s_cb_calls);
    CHECK(cgl_emitter_active(s_em) == 1u, "and it is still alive");

    /* KILL reaps the particle where it stands. */
    em_trigger_setup(0u, CGL_EMITTER_HIT_KILL, 0xFFu);
    for (step = 0; step < 20; step++)
    {
        cgl_emitter_step(s_em);
    }
    CHECK(s_cb_calls == 1, "KILL happens on the first entry (%d)", s_cb_calls);
    CHECK(cgl_emitter_active(s_em) == 0u, "and the particle is gone");
    CHECK(cgl_emitter_died(s_em) == 1u, "counted as died");
    CHECK(cgl_emitter_pos_q4(s_em, 0u, 1) == 0, "a dead slot reads as zero");

    /* STICK pins it: velocity zero, resting, still ageing, and **not** tested again. */
    em_trigger_setup(0u, CGL_EMITTER_HIT_STICK, 0xFFu);
    for (step = 0; step < 10; step++)
    {
        cgl_emitter_step(s_em);
    }
    {
        const uint16_t idx = em_first_alive();
        int32_t y_at_stick;

        CHECK(s_cb_calls == 1, "sticking fires once (%d)", s_cb_calls);
        CHECK(cgl_emitter_vel_q4(s_em, idx, 1) == 0, "a stuck particle has no velocity");
        CHECK((cgl_emitter_flags(s_em, idx) & (uint8_t)CGL_EMITTER_PF_RESTING) != 0u,
              "and is resting");
        y_at_stick = (int32_t)cgl_emitter_pos_q4(s_em, idx, 1);
        cgl_emitter_step(s_em);
        CHECK(cgl_emitter_pos_q4(s_em, idx, 1) == (int16_t)y_at_stick,
              "a resting particle does not move");
        CHECK(s_cb_calls == 1, "and it is not tested against the collider again (%d)", s_cb_calls);
        CHECK(cgl_emitter_life(s_em, idx) < 100u, "but it still ages: %u",
              (unsigned)cgl_emitter_life(s_em, idx));
    }

    /* The tag filter: one callback, several emitters, and only one of them acts. */
    em_trigger_setup(3u, CGL_EMITTER_HIT_KILL, 9u); /* only tag 9 is acted on */
    for (step = 0; step < 20; step++)
    {
        cgl_emitter_step(s_em);
    }
    CHECK(s_cb_calls > 0, "the callback is still called for the other tag");
    CHECK(s_cb_last_tag == 3u, "and it is told the right tag");
    CHECK(cgl_emitter_active(s_em) == 1u, "but it did not kill this particle");
}

/* -------------------------------------------------------------------------- */
/* 9. the colour ramp                                                         */
/* -------------------------------------------------------------------------- */

static void test_ramp(void)
{
    uint16_t c = 0u;
    uint16_t a = 0u;
    uint32_t rejected;

    em_begin();

    /* Two stops: the ends are exact, not "approximately the end". */
    cgl_emitter_set_ramp2(s_em, C_RED, 256u, C_BLUE, 0u);
    cgl_emitter_sample(s_em, 0u, &c, &a);
    CHECK(c == C_RED && a == 256u, "t=0 is exactly the first stop");
    cgl_emitter_sample(s_em, 255u, &c, &a);
    CHECK(c == C_BLUE && a == 0u, "t=255 is exactly the last stop");

    /* The midpoint, and the assertion that has no tolerance at all: interpolating
       the *packed* RGB565 word would put green = 32 here, because the difference of
       the two endpoints borrows across the field boundary. */
    cgl_emitter_sample(s_em, 128u, &c, &a);
    CHECK(green(c) == 0, "red -> blue must never pass through green (green = %d)", green(c));
    CHECK(red(c) > 0 && blue(c) > 0, "the midpoint is a mix of both (r=%d b=%d)", red(c), blue(c));
    CHECK(red(c) + blue(c) >= 30 && red(c) + blue(c) <= 32,
          "and the mix is a mix, not a snap to one end (r+b = %d)", red(c) + blue(c));
    CHECK(a > 100u && a < 160u, "the alpha interpolates too (%u)", (unsigned)a);

    /* Monotone across the whole ramp: no wrap, no jump. */
    {
        int32_t prev_r = 32;
        int32_t prev_b = -1;
        int32_t prev_a = 300;
        int t;

        for (t = 0; t <= 255; t += 5)
        {
            cgl_emitter_sample(s_em, (uint8_t)t, &c, &a);
            CHECK(red(c) <= prev_r, "red must fall monotonically (t=%d: %d > %d)", t, red(c), (int)prev_r);
            CHECK(blue(c) >= prev_b, "blue must rise monotonically (t=%d)", t);
            CHECK((int32_t)a <= prev_a, "alpha must fall monotonically (t=%d)", t);
            prev_r = red(c);
            prev_b = blue(c);
            prev_a = a;
        }
    }

    /* Past the last stop the last stop holds -- it does not wrap to the first. */
    cgl_emitter_clear_ramp(s_em);
    CHECK(cgl_emitter_add_stop(s_em, 0u, C_RED, 256u), "stop 0");
    CHECK(cgl_emitter_add_stop(s_em, 100u, C_BLUE, 128u), "stop 100");
    cgl_emitter_sample(s_em, 255u, &c, &a);
    CHECK(c == C_BLUE && a == 128u, "past the last stop the value holds (c=%04X a=%u)",
          (unsigned)c, (unsigned)a);

    /* Out of order, duplicate, out of range, and full: four refusals, counted. */
    rejected = cgl_emitter_rejected();
    CHECK(!cgl_emitter_add_stop(s_em, 50u, C_RED, 256u), "a stop before the last one is refused");
    CHECK(!cgl_emitter_add_stop(s_em, 100u, C_RED, 256u), "a duplicate t is refused (it would divide by zero)");
    CHECK(!cgl_emitter_add_stop(s_em, 200u, C_RED, 300u), "an alpha above 256 is refused");
    CHECK(cgl_emitter_rejected() == rejected + 3u, "three refusals, counted (got %lu)",
          (unsigned long)(cgl_emitter_rejected() - rejected));
    CHECK(cgl_emitter_get_desc(s_em)->stop_count == 2u, "and the ramp is unchanged");

    {
        int i;

        CHECK(cgl_emitter_add_stop(s_em, 200u, C_WHITE, 256u), "an in-order stop is accepted");
        CHECK(cgl_emitter_add_stop(s_em, 220u, C_WHITE, 256u), "and another");
        for (i = 0; i < 8; i++)
        {
            (void)cgl_emitter_add_stop(s_em, (uint8_t)(230 + (i * 2)), C_WHITE, 256u);
        }
        CHECK(cgl_emitter_get_desc(s_em)->stop_count <= (uint8_t)CGL_EMITTER_RAMP_STOPS,
              "the ramp never exceeds its stop count");
        CHECK(cgl_emitter_rejected() > rejected, "and the overflow was counted");
    }

    /* The flat colour path. */
    cgl_emitter_set_color(s_em, C_WHITE);
    CHECK(cgl_emitter_get_desc(s_em)->stop_count == 0u, "set_color clears the ramp");
    cgl_emitter_sample(s_em, 128u, &c, &a);
    CHECK(c == C_WHITE && a == 256u, "a flat colour is the same at every age");

    /* The combined look: a particle's colour comes from its own age. */
    em_begin();
    em_desc_ramp2(C_WHITE, 256u, C_RED, 0u);
    s_d.life_min = 11u;
    s_d.life_max = 11u;
    em_apply();
    CHECK(cgl_emitter_emit(s_em, 1u) == 1u, "spawn");
    cgl_emitter_particle_look(s_em, &s_em->particle[em_first_alive()], &c, &a);
    CHECK(c == C_WHITE && a == 256u, "a newborn particle is the first stop");
    {
        int i;

        for (i = 0; i < 10; i++)
        {
            cgl_emitter_step(s_em);
        }
    }
    cgl_emitter_particle_look(s_em, &s_em->particle[em_first_alive()], &c, &a);
    CHECK(c == C_RED && a == 0u, "and a dying one is the last stop");
}

/* -------------------------------------------------------------------------- */
/* 10. descriptor validation                                                  */
/* -------------------------------------------------------------------------- */

static void test_desc_rejection(void)
{
    cgl_emitter_desc_t bad;
    uint32_t rejected;
    const cgl_emitter_desc_t *live;

    em_begin();
    live = cgl_emitter_get_desc(s_em);
    CHECK(live->life_max == 48u, "the preset's life range is the reference one");

    rejected = cgl_emitter_rejected();

    cgl_emitter_desc_default(&bad);
    bad.life_max = 0u;
    CHECK(!cgl_emitter_set_desc(s_em, &bad), "a zero lifetime is refused (every particle born dead)");

    cgl_emitter_desc_default(&bad);
    bad.life_min = 0u;
    CHECK(!cgl_emitter_set_desc(s_em, &bad), "a zero minimum lifetime is refused");

    cgl_emitter_desc_default(&bad);
    bad.life_min = 20u;
    bad.life_max = 10u;
    CHECK(!cgl_emitter_set_desc(s_em, &bad), "an inverted lifetime range is refused");

    cgl_emitter_desc_default(&bad);
    bad.vmin_q4 = 100;
    bad.vmax_q4 = 50;
    CHECK(!cgl_emitter_set_desc(s_em, &bad), "an inverted speed range is refused");

    cgl_emitter_desc_default(&bad);
    bad.vmin_q4 = -10;
    CHECK(!cgl_emitter_set_desc(s_em, &bad), "a negative speed is refused (a direction is the cone's job)");

    cgl_emitter_desc_default(&bad);
    bad.shape = 9u;
    CHECK(!cgl_emitter_set_desc(s_em, &bad), "an unknown shape is refused");

    cgl_emitter_desc_default(&bad);
    bad.shape = CGL_EMITTER_SHAPE_DISC;
    bad.shape_w_q4 = 0;
    CHECK(!cgl_emitter_set_desc(s_em, &bad), "a zero-radius disc is refused");

    cgl_emitter_desc_default(&bad);
    bad.size = 0u;
    CHECK(!cgl_emitter_set_desc(s_em, &bad), "a zero draw size is refused");
    cgl_emitter_desc_default(&bad);
    bad.size = 9u;
    CHECK(!cgl_emitter_set_desc(s_em, &bad), "a 9 px draw size is refused");

    cgl_emitter_desc_default(&bad);
    bad.draw = 7u;
    CHECK(!cgl_emitter_set_desc(s_em, &bad), "an unknown draw mode is refused");

    cgl_emitter_desc_default(&bad);
    bad.drag_shift = 16u;
    CHECK(!cgl_emitter_set_desc(s_em, &bad), "an annihilating drag shift is refused");

    cgl_emitter_desc_default(&bad);
    bad.stop_count = (uint8_t)CGL_EMITTER_RAMP_STOPS + 1u;
    CHECK(!cgl_emitter_set_desc(s_em, &bad), "a ramp longer than the table is refused");

    cgl_emitter_desc_default(&bad);
    bad.stop[1].t = bad.stop[0].t;
    CHECK(!cgl_emitter_set_desc(s_em, &bad), "a non-ascending preset ramp is refused");

    CHECK(cgl_emitter_rejected() == rejected + 13u, "13 refusals, counted (got %lu)",
          (unsigned long)(cgl_emitter_rejected() - rejected));

    /* The live descriptor is bit for bit what it was: a rejected set is a no-op, not
       a partial application. */
    CHECK(cgl_emitter_get_desc(s_em)->life_max == 48u, "the emitter kept its own descriptor");
    CHECK(cgl_emitter_get_desc(s_em)->vmax_q4 == 64, "all of it");
    CHECK(cgl_emitter_get_desc(s_em)->draw == CGL_EMITTER_DRAW_DOT, "all of it");

    /* NULL means "the reference preset". */
    CHECK(cgl_emitter_set_desc(s_em, NULL), "NULL installs the preset");
    CHECK(cgl_emitter_get_desc(s_em)->life_max == 48u, "and it is the reference one");
}

/* -------------------------------------------------------------------------- */
/* 11. determinism                                                            */
/* -------------------------------------------------------------------------- */

static void test_determinism(void)
{
    static cgl_emitter_storage_t a_store;
    static cgl_emitter_storage_t b_store;
    cgl_emitter_t *a = cgl_emitter_init(&a_store, (uint32_t)sizeof(a_store));
    cgl_emitter_t *b = cgl_emitter_init(&b_store, (uint32_t)sizeof(b_store));
    int i;

    CHECK(a != NULL && b != NULL, "two emitters");
    /* A descriptor with turbulence, a wide cone and a rect shape: everything that
       draws from the random stream. */
    cgl_emitter_desc_default(&s_d);
    s_d.rate_q8 = 512u;
    s_d.cone_a = 90u;
    s_d.turb_q4 = 32;
    s_d.shape = CGL_EMITTER_SHAPE_RECT;
    s_d.shape_w_q4 = CGL_EMITTER_PX(6);
    s_d.shape_h_q4 = CGL_EMITTER_PX(3);
    CHECK(cgl_emitter_set_desc(a, &s_d), "valid on a");
    CHECK(cgl_emitter_set_desc(b, &s_d), "valid on b");

    for (i = 0; i < 30; i++)
    {
        cgl_emitter_step(a);
        cgl_emitter_step(b);
    }

    CHECK(cgl_emitter_active(a) == cgl_emitter_active(b), "the same number of particles");
    CHECK(cgl_emitter_spawned(a) == cgl_emitter_spawned(b), "the same number of spawns");
    for (i = 0; i < (int)CGL_EMITTER_MAX; i++)
    {
        if ((cgl_emitter_pos_q4(a, (uint16_t)i, 0) != cgl_emitter_pos_q4(b, (uint16_t)i, 0)) ||
            (cgl_emitter_pos_q4(a, (uint16_t)i, 1) != cgl_emitter_pos_q4(b, (uint16_t)i, 1)) ||
            (cgl_emitter_vel_q4(a, (uint16_t)i, 0) != cgl_emitter_vel_q4(b, (uint16_t)i, 0)) ||
            (cgl_emitter_life(a, (uint16_t)i) != cgl_emitter_life(b, (uint16_t)i)))
        {
            CHECK(0, "particle %d differs between two emitters seeded the same way", i);
            break;
        }
    }
}

/* -------------------------------------------------------------------------- */
/* 12. the painter                                                            */
/* -------------------------------------------------------------------------- */

static void test_painter(void)
{
    uint16_t painted;

    /* PIXEL: exactly one pixel, and it is the ramp's colour at the particle's age. */
    em_single(100, 80, CGL_EMITTER_UP, 0);
    s_d.draw = CGL_EMITTER_DRAW_PIXEL;
    s_d.size = 1u;
    em_desc_ramp2(C_WHITE, 256u, C_WHITE, 256u);
    em_apply();

    fb_fill(C_BG);
    canvas_full();
    painted = cgl_emitter_view_draw_band(s_em, &s_canvas, 0, (int16_t)FB_H);
    CHECK(painted == 1u, "one particle painted");
    CHECK(PX(100, 80) == C_WHITE, "a PIXEL particle is one white pixel");
    CHECK(PX(101, 80) == C_BG, "and exactly one");

    /* Alpha 0 contributes nothing -- which is what makes an end stop of alpha 0 a
       real fade rather than a fade plus a write of the background colour. */
    em_desc_ramp2(C_WHITE, 0u, C_WHITE, 0u);
    em_apply();
    fb_fill(C_BG);
    canvas_full();
    painted = cgl_emitter_view_draw_band(s_em, &s_canvas, 0, (int16_t)FB_H);
    CHECK(painted == 0u, "a fully transparent particle is skipped");
    CHECK(PX(100, 80) == C_BG, "and the framebuffer is untouched");

    /* DOT: a size x size block centred on the particle. */
    s_d.draw = CGL_EMITTER_DRAW_DOT;
    s_d.size = 3u;
    em_desc_ramp2(C_WHITE, 256u, C_WHITE, 256u);
    em_apply();
    fb_fill(C_BG);
    canvas_full();
    cgl_emitter_view_draw_band(s_em, &s_canvas, 0, (int16_t)FB_H);
    CHECK(PX(99, 79) == C_WHITE && PX(100, 79) == C_WHITE && PX(101, 79) == C_WHITE &&
              PX(99, 81) == C_WHITE && PX(101, 81) == C_WHITE,
          "a 3 px dot covers 3x3 around the centre");
    CHECK(PX(98, 79) == C_BG && PX(102, 79) == C_BG, "and no more");

    /* The band margin: a 3 px dot whose centre is ON the first row of the band still
       has rows inside it, and one whose centre is one row ABOVE the band has a row
       inside too. Dropping either leaves a seam every CGL_CFG_BAND_H rows -- the
       defect the particles painter shipped with once. */
    fb_fill(C_BG);
    canvas_band(80, BAND); /* rows 80..83 */
    painted = cgl_emitter_view_draw_band(s_em, &s_canvas, 80, (int16_t)(80 + BAND));
    CHECK(painted == 1u, "a dot straddling the band edge must still be painted (%u)", painted);
    CHECK(PX(100, 80) == C_WHITE, "its row inside the band is there");

    em_single(100, 79, CGL_EMITTER_UP, 0); /* one row above the band */
    s_d.draw = CGL_EMITTER_DRAW_DOT;
    s_d.size = 3u;
    em_desc_ramp2(C_WHITE, 256u, C_WHITE, 256u);
    em_apply();
    fb_fill(C_BG);
    canvas_band(80, BAND);
    painted = cgl_emitter_view_draw_band(s_em, &s_canvas, 80, (int16_t)(80 + BAND));
    CHECK(painted == 1u, "a dot one row above the band overlaps it and must be painted (%u)", painted);
    CHECK(PX(100, 80) == C_WHITE, "its bottom row is inside the band");

    /* ...and a dot that is entirely outside the band is not. */
    em_single(100, 76, CGL_EMITTER_UP, 0); /* rows 75..77, the band starts at 80 */
    s_d.draw = CGL_EMITTER_DRAW_DOT;
    s_d.size = 3u;
    em_apply();
    fb_fill(C_BG);
    canvas_band(80, BAND);
    painted = cgl_emitter_view_draw_band(s_em, &s_canvas, 80, (int16_t)(80 + BAND));
    CHECK(painted == 0u, "a dot three rows away is not (%u)", painted);

    /* GLOW: a soft round blob, not a square. */
    em_single(100, 80, CGL_EMITTER_UP, 0);
    s_d.draw = CGL_EMITTER_DRAW_GLOW;
    s_d.size = 3u;
    em_desc_ramp2(C_WHITE, 256u, C_WHITE, 256u);
    em_apply();
    fb_fill(C_BG);
    canvas_full();
    painted = cgl_emitter_view_draw_band(s_em, &s_canvas, 0, (int16_t)FB_H);
    CHECK(painted == 1u, "the glow painted");
    CHECK(green(PX(100, 80)) == 63, "the centre of a glow is full (%d)", green(PX(100, 80)));
    CHECK(green(PX(103, 80)) > 5 && green(PX(103, 80)) < 58,
          "its edge is a ramp, not a step (%d)", green(PX(103, 80)));
    CHECK(PX(107, 80) == C_BG, "and it ends before 7 px");
    CHECK(green(PX(100, 83)) > 5 && green(PX(100, 83)) < 58,
          "it is round: the vertical edge ramps too (%d)", green(PX(100, 83)));

    /* The horizontal bound is the canvas width, so a particle past the right edge is
       culled rather than wrapped. */
    em_single(FB_W + 20, 80, CGL_EMITTER_UP, 0);
    fb_fill(C_BG);
    canvas_full();
    CHECK(cgl_emitter_view_draw_band(s_em, &s_canvas, 0, (int16_t)FB_H) == 0u,
          "a particle off the right edge is culled");

    /* Degenerate arguments: NULL anywhere is a no-op, not a crash. */
    CHECK(cgl_emitter_view_draw_band(NULL, &s_canvas, 0, (int16_t)FB_H) == 0u, "NULL emitter");
    CHECK(cgl_emitter_view_draw_band(s_em, NULL, 0, (int16_t)FB_H) == 0u, "NULL canvas");
}

/* -------------------------------------------------------------------------- */
/* 13. the gallery                                                            */
/* -------------------------------------------------------------------------- */

/**
 * Four emitters, one panel: a fire, a smoke plume, a fountain of sparks that bounce
 * on a floor, and a press ripple. Run for 90 steps and painted band by band, exactly
 * the way `cgl_display_present()` drives a widget.
 *
 * This is the one part of the test that is judged by eye -- and it is why it exists,
 * because the properties above are all measurable and none of them says "does it
 * look like fire".
 */
static cgl_emitter_storage_t s_fire_store;
static cgl_emitter_storage_t s_smoke_store;
static cgl_emitter_storage_t s_spark_store;
static cgl_emitter_storage_t s_ripple_store;

static void gallery(void)
{
    cgl_emitter_t *fire = cgl_emitter_init(&s_fire_store, (uint32_t)sizeof(s_fire_store));
    cgl_emitter_t *smoke = cgl_emitter_init(&s_smoke_store, (uint32_t)sizeof(s_smoke_store));
    cgl_emitter_t *spark = cgl_emitter_init(&s_spark_store, (uint32_t)sizeof(s_spark_store));
    cgl_emitter_t *ripple = cgl_emitter_init(&s_ripple_store, (uint32_t)sizeof(s_ripple_store));
    cgl_emitter_desc_t d;
    int i;
    int16_t y;

    CHECK(fire != NULL && smoke != NULL && spark != NULL && ripple != NULL, "four emitters");

    /* --- fire: a wide, short, hot source at the bottom, rising and fading out --- */
    cgl_emitter_desc_default(&d);
    d.ox_q4 = CGL_EMITTER_PX(70);
    d.oy_q4 = CGL_EMITTER_PX(146);
    d.shape = CGL_EMITTER_SHAPE_RECT;
    d.shape_w_q4 = CGL_EMITTER_PX(9);
    d.shape_h_q4 = CGL_EMITTER_PX(2);
    d.dir_a = CGL_EMITTER_UP;
    d.cone_a = 18u;
    d.vmin_q4 = 6;
    d.vmax_q4 = 20;
    d.life_min = 40u;
    d.life_max = 80u;
    d.ay_q4 = -1;
    d.turb_q4 = 1;
    d.drag_shift = 4u;
    d.rate_q8 = 384u; /* 1.5 a step over a ~60 step life: ~90 of the 128 slots */
    d.size = 2u;
    d.draw = CGL_EMITTER_DRAW_DOT;
    d.stop_count = 3u;
    d.stop[0].t = 0u;   d.stop[0].color = CGL_EMITTER_RGB565(255, 255, 220); d.stop[0].alpha_q8 = 256u;
    d.stop[1].t = 90u;  d.stop[1].color = CGL_EMITTER_RGB565(255, 140, 16);  d.stop[1].alpha_q8 = 220u;
    d.stop[2].t = 255u; d.stop[2].color = CGL_EMITTER_RGB565(96, 16, 0);     d.stop[2].alpha_q8 = 0u;
    CHECK(cgl_emitter_set_desc(fire, &d), "the fire preset validates");

    /* --- smoke: slower, longer lived, round, grey, and it outlives the fire --- */
    cgl_emitter_desc_default(&d);
    d.ox_q4 = CGL_EMITTER_PX(70);
    d.oy_q4 = CGL_EMITTER_PX(142); /* the same base as the fire: one plume, not two */
    d.shape = CGL_EMITTER_SHAPE_RECT;
    d.shape_w_q4 = CGL_EMITTER_PX(12);
    d.shape_h_q4 = CGL_EMITTER_PX(4);
    d.dir_a = CGL_EMITTER_UP;
    d.cone_a = 30u;
    d.vmin_q4 = 4;
    d.vmax_q4 = 14;
    d.life_min = 110u;
    d.life_max = 190u;
    d.ay_q4 = -1;
    d.turb_q4 = 1;
    d.drag_shift = 3u;
    d.rate_q8 = 192u; /* 0.75 a step over a ~150 step life: ~112 slots (a plume, not blobs) */
    d.size = 3u;
    d.draw = CGL_EMITTER_DRAW_GLOW;
    d.stop_count = 3u;
    d.stop[0].t = 0u;   d.stop[0].color = CGL_EMITTER_RGB565(150, 150, 158); d.stop[0].alpha_q8 = 80u;
    d.stop[1].t = 120u; d.stop[1].color = CGL_EMITTER_RGB565(90, 92, 100);   d.stop[1].alpha_q8 = 150u;
    d.stop[2].t = 255u; d.stop[2].color = CGL_EMITTER_RGB565(40, 42, 50);    d.stop[2].alpha_q8 = 0u;
    CHECK(cgl_emitter_set_desc(smoke, &d), "the smoke preset validates");

    /* --- sparks: a fan from the top right, falling on a floor --- */
    cgl_emitter_desc_default(&d);
    d.ox_q4 = CGL_EMITTER_PX(250);
    d.oy_q4 = CGL_EMITTER_PX(34);
    d.shape = CGL_EMITTER_SHAPE_POINT;
    d.dir_a = CGL_EMITTER_DOWN;
    d.cone_a = 60u;
    d.vmin_q4 = 20;
    d.vmax_q4 = 80;
    d.life_min = 60u;
    d.life_max = 110u;
    d.ay_q4 = 1;
    d.drag_shift = 4u;
    d.rate_q8 = 256u; /* one a step over a ~85 step life: ~85 slots */
    d.size = 1u;
    d.draw = CGL_EMITTER_DRAW_PIXEL;
    d.stop_count = 3u;
    d.stop[0].t = 0u;   d.stop[0].color = CGL_EMITTER_RGB565(255, 255, 255); d.stop[0].alpha_q8 = 256u;
    d.stop[1].t = 70u;  d.stop[1].color = CGL_EMITTER_RGB565(255, 200, 80);  d.stop[1].alpha_q8 = 256u;
    d.stop[2].t = 255u; d.stop[2].color = CGL_EMITTER_RGB565(200, 60, 0);    d.stop[2].alpha_q8 = 0u;
    CHECK(cgl_emitter_set_desc(spark, &d), "the spark preset validates");
    /* The floor is 10 px thick and the fastest spark travels 5 px a step, so the
       containment test cannot be skipped (see the WARNING in cgl_emitter.h). */
    cgl_emitter_set_collider(spark, cgl_emitter_box_wh(200, 146, 120, 10),
                             CGL_EMITTER_COLLIDER_SOLID, 128u);
    cgl_emitter_set_tag(spark, 1u);

    /* --- the press ripple: one explicit burst every 30 steps, no gravity --- */
    cgl_emitter_desc_default(&d);
    d.ox_q4 = CGL_EMITTER_PX(180);
    d.oy_q4 = CGL_EMITTER_PX(96);
    d.shape = CGL_EMITTER_SHAPE_POINT;
    d.dir_a = 0u;
    d.cone_a = 128u;
    d.vmin_q4 = 24;
    d.vmax_q4 = 24;
    d.life_min = 30u;
    d.life_max = 30u;
    d.ay_q4 = 0;
    d.drag_shift = 0u;
    d.rate_q8 = 0u;
    d.size = 2u;
    d.draw = CGL_EMITTER_DRAW_DOT;
    d.stop_count = 2u;
    d.stop[0].t = 0u;   d.stop[0].color = CGL_EMITTER_RGB565(120, 220, 255); d.stop[0].alpha_q8 = 230u;
    d.stop[1].t = 255u; d.stop[1].color = CGL_EMITTER_RGB565(40, 120, 255);  d.stop[1].alpha_q8 = 0u;
    CHECK(cgl_emitter_set_desc(ripple, &d), "the ripple preset validates");

    /* --- run --- */
    for (i = 0; i < 100; i++)
    {
        /* The last burst is at i = 90, i.e. ten steps old when the frame is painted:
           a ripple emitted exactly `life` steps before the draw would be dead and the
           gallery would silently lose one of its four effects. */
        if ((i % 30) == 0)
        {
            (void)cgl_emitter_emit(ripple, 40u);
        }
        cgl_emitter_step(fire);
        cgl_emitter_step(smoke);
        cgl_emitter_step(spark);
        cgl_emitter_step(ripple);
    }

    printf("  gallery: fire %u, smoke %u, sparks %u (%lu bounces), ripple %u\n",
           (unsigned)cgl_emitter_active(fire), (unsigned)cgl_emitter_active(smoke),
           (unsigned)cgl_emitter_active(spark), (unsigned long)cgl_emitter_collisions(spark),
           (unsigned)cgl_emitter_active(ripple));

    CHECK(cgl_emitter_active(fire) > 10u, "the fire is alive");
    CHECK(cgl_emitter_active(smoke) > 5u, "the smoke is alive");
    CHECK(cgl_emitter_active(spark) > 10u, "the sparks are alive");
    CHECK(cgl_emitter_collisions(spark) > 0u, "the sparks reached the floor");
    CHECK(cgl_emitter_active(ripple) > 0u, "the ripple is in flight");
    CHECK(cgl_emitter_dropped(spark) <= 2u, "and the spark pool was big enough");

    /* --- paint, band by band, exactly like cgl_display_present() --- */
    fb_fill(C_BG);
    for (y = 0; y < (int16_t)FB_H; y = (int16_t)(y + BAND))
    {
        int16_t h = BAND;

        if ((int16_t)(y + h) > (int16_t)FB_H)
        {
            h = (int16_t)(FB_H - y);
        }
        canvas_band(y, h);

        /* The floor the sparks land on, and a panel edge, drawn per band because a
           band canvas can only paint its own rows. */
        if ((y + h) > 146)
        {
            cgl_canvas_fill_rect(&s_canvas, cgl_rect_wh(200, 146, 120, 10), CGL_RGB565(38, 42, 54));
            cgl_canvas_hline(&s_canvas, 200, 319, 146, CGL_RGB565(70, 78, 96));
        }

        (void)cgl_emitter_view_draw_band(smoke, &s_canvas, y, (int16_t)(y + h));
        (void)cgl_emitter_view_draw_band(fire, &s_canvas, y, (int16_t)(y + h));
        (void)cgl_emitter_view_draw_band(spark, &s_canvas, y, (int16_t)(y + h));
        (void)cgl_emitter_view_draw_band(ripple, &s_canvas, y, (int16_t)(y + h));
    }

    img_dump_ppm("build/emitter_test.ppm", 0, s_fb, FB_W, FB_H);
    img_dump_bmp("build/emitter_test.bmp", 0, s_fb, FB_W, FB_H);

    /* The gallery is not a screenshot test, but it must not be a blank one either:
       "the emitters ran and nothing appears" is the one failure a visual check would
       catch and the assertions above would not. */
    {
        int32_t lit = 0;

        for (i = 0; i < (int32_t)(FB_W * FB_H); i++)
        {
            lit += (s_fb[i] != C_BG);
        }
        CHECK(lit > 1500, "the gallery painted something (%d pixels)", (int)lit);
    }
}

/* -------------------------------------------------------------------------- */

int main(void)
{
    printf("cgl_emitter host test\n");

    test_init();
    test_rate();
    test_spawn();
    test_life();
    test_forces();
    test_bounds();
    test_solid_bounce();
    test_trigger();
    test_ramp();
    test_desc_rejection();
    test_determinism();
    test_painter();
    gallery();

    printf("%s (%d failures)\n", (s_fails == 0) ? "PASS" : "FAIL", s_fails);
    return (s_fails == 0) ? 0 : 1;
}
