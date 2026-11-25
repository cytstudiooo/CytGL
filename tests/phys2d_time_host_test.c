// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    phys2d_time_host_test.c
  * @brief   PC-side test: the physics world's own clock (`cgl_phys2d_set_time_scale`,
  *          `cgl_phys2d_advance`).
  *
  *  What a picture cannot settle
  *  ----------------------------
  *  Slow motion looks like slow motion whether it is right or wrong, so every claim
  *  here is a **number**, and most of them are exact:
  *
  *    1. `advance()` at the default scale is **byte for byte** `step()`. Not "close"
  *       -- the same bytes, for 200 frames, on a scene with collisions. This is the
  *       property that lets a page switch from one to the other without re-tuning
  *       anything, and it is the reason the scale defaults to real time rather than
  *       to "off".
  *    2. the rate is exact and drift-free: after `F` frames at scale `s`, exactly
  *       `s*F/256` sub-steps have run. Not "about", not "within one" -- the
  *       accumulator is integer, so the test recomputes the number with `s*F/256`
  *       and compares. A scale of 200 is then checked against its *hand-written*
  *       frame pattern (0,1,1,1,0), so the check is not "the same formula twice".
  *    3. a frozen world is **byte-identical** to one that was never stepped, and its
  *       `step` counter does not move -- which is what keeps the depth sort from
  *       re-sorting a scene that did not change (the sort's stamp is `step`).
  *    4. the accumulator is reset by `cgl_phys2d_reset()` and the scale is not left
  *       at 0 for a zero-initialised world: a reset world runs at real time.
  *    5. out-of-range scales are clamped **and counted**, not silently absorbed.
 *    6. the constraint API **links** in this build (where the pool is compiled out)
 *       and refuses with a counter, instead of quietly doing nothing -- and so does
 *       the capsule (barrier) API, for the same reason.
  *
  *  Links `cytgl_ext` and includes only `<ext/...>` -- no framework header, no demo
  *  include path -- so it is also the file that would notice a `cgl_phys2d` that
  *  started depending on something.
  *
  *    ctest --test-dir build/host -R phys2d_time --output-on-failure
  ******************************************************************************
  */
#include <stdio.h>
#include <string.h>
#include <stdbool.h>

#include <ext/cgl_phys2d.h>

static int s_fails = 0;

static void check(bool ok, const char *what)
{
    printf("  [%s] %s\n", ok ? " OK " : "FAIL", what);
    if (!ok)
    {
        s_fails++;
    }
}

/**
 * A small scene with several moving bodies, deliberately **not** collision free:
 * the point of the byte-for-byte comparison is that it covers the whole step --
 * broad phase, solver, the 2.5D launch hop -- and not just the integration of a
 * single body. The velocities stay well under `CGL_PHYS2D_MAX_VELOCITY` (8 px/step)
 * so that nothing is clamped, which would mask a difference in the interesting
 * range.
 */
static void build(cgl_phys2d_t *w)
{
    int i;

    cgl_phys2d_reset(w);
    for (i = 0; i < 5; i++)
    {
        (void)cgl_phys2d_add(w,
                             (int16_t)((70 + (i * 26)) * CGL_PHYS2D_ONE),
                             (int16_t)((60 + (i * 9)) * CGL_PHYS2D_ONE),
                             (int16_t)(i * (CGL_PHYS2D_ONE / 2)),
                             (int16_t)(-(i * (CGL_PHYS2D_ONE / 4))),
                             (int16_t)(6 * CGL_PHYS2D_ONE),
                             0u);
    }
}

/** Everything a step can change: the bodies and the counter the depth sort uses as its stamp. */
static bool same(const cgl_phys2d_t *a, const cgl_phys2d_t *b)
{
    if ((a->count != b->count) || (a->step != b->step))
    {
        return false;
    }
    return memcmp(a->body, b->body,
                  (size_t)a->count * sizeof(cgl_phys2d_body_t)) == 0;
}

int main(void)
{
    cgl_phys2d_t a;
    cgl_phys2d_t b;
    unsigned f;
    int i;

    printf("=== cgl_phys2d: the world's own clock ===\n");
    printf("real time = %u/256,  sizeof(cgl_phys2d_t) = %u B,  springs in this build = %d\n\n",
           (unsigned)CGL_PHYS2D_TIME_ONE, (unsigned)sizeof(cgl_phys2d_t),
           (int)CGL_PHYS2D_MAX_SPRINGS);

    /* ----------------------------------------------------------------------- */
    printf("== 1) The default is real time, and advance() is then literally step() ==\n");
    /* ----------------------------------------------------------------------- */
    build(&a);
    build(&b);
    check(cgl_phys2d_time_scale(&a) == (uint16_t)CGL_PHYS2D_TIME_ONE,
          "a freshly reset world runs at real time (not frozen -- 0 is a setting, not a default)");
    check(cgl_phys2d_time_accum(&a) == 0u, "and its sub-step accumulator starts empty");

    {
        bool identical = true;
        bool returned_one = true;

        for (f = 0u; f < 200u; f++)
        {
            cgl_phys2d_step(&a);
            returned_one = (returned_one && (cgl_phys2d_advance(&b) == 1u));
            if (!same(&a, &b))
            {
                identical = false;
                break;
            }
        }
        check(identical, "200 frames of advance() are byte-identical to 200 frames of step()");
        check(returned_one, "and advance() reports exactly one sub-step every frame");
    }
    check(a.step == 200u, "the sub-step counter agrees with the number of frames");
    check(cgl_phys2d_time_accum(&b) == 0u, "and the accumulator returns to 0 after every frame");

    /* ----------------------------------------------------------------------- */
    printf("\n== 2) Frozen: scale 0 moves nothing at all ==\n");
    /* ----------------------------------------------------------------------- */
    build(&a);
    build(&b); /* b is never stepped */
    cgl_phys2d_set_time_scale(&a, 0u);
    {
        uint32_t ran = 0u;

        for (f = 0u; f < 60u; f++)
        {
            ran += (uint32_t)cgl_phys2d_advance(&a);
        }
        check(ran == 0u, "60 frames at scale 0 run zero sub-steps");
        check(same(&a, &b), "and the world is byte-identical to one that was never stepped");
        check(a.step == 0u,
              "and `step` (the depth sort's stamp) did not move, so a frozen scene is not re-sorted");
        check(cgl_phys2d_time_accum(&a) == 0u, "and the accumulator is still 0 (0 + 0 never carries)");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 3) The rate is exact: after F frames at scale s, exactly s*F/256 sub-steps ==\n");
    /* ----------------------------------------------------------------------- */
    {
        static const uint16_t SCALES[] = {0u, 1u, 32u, 64u, 127u, 128u, 200u, 255u, 256u};
        const uint32_t frames = 1000u;
        uint32_t prev = 0u;
        bool monotone = true;
        bool exact = true;

        for (i = 0; i < (int)(sizeof(SCALES) / sizeof(SCALES[0])); i++)
        {
            const uint16_t s = SCALES[i];
            const uint32_t expect = ((uint32_t)s * frames) / (uint32_t)CGL_PHYS2D_TIME_ONE;
            const uint32_t expect_accum = ((uint32_t)s * frames) % (uint32_t)CGL_PHYS2D_TIME_ONE;
            uint32_t ran = 0u;

            build(&a);
            cgl_phys2d_set_time_scale(&a, s);
            for (f = 0u; f < frames; f++)
            {
                ran += (uint32_t)cgl_phys2d_advance(&a);
            }

            printf("     scale %3u: %4u sub-steps (s*F/256 = %4u), accum %u\n",
                   (unsigned)s, (unsigned)a.step, (unsigned)expect, (unsigned)cgl_phys2d_time_accum(&a));

            if ((a.step != expect) || (ran != expect) ||
                (cgl_phys2d_time_accum(&a) != (uint16_t)expect_accum))
            {
                exact = false;
            }
            if (a.step < prev)
            {
                monotone = false;
            }
            prev = a.step;
        }
        check(exact, "the sub-step count is exactly s*F/256 for every scale, with the remainder in the accumulator");
        check(monotone, "and a larger scale never runs fewer sub-steps");
    }

    /* The pattern, not the formula: 200/256 means 3 steps every 4 frames in a
       particular alignment, and the first five frames are 0,1,1,1,0. */
    {
        static const uint8_t EXPECT[5] = {0u, 1u, 1u, 1u, 0u};
        bool ok = true;

        build(&a);
        cgl_phys2d_set_time_scale(&a, 200u);
        for (f = 0u; f < 5u; f++)
        {
            if (cgl_phys2d_advance(&a) != EXPECT[f])
            {
                ok = false;
            }
        }
        check(ok, "and scale 200's first five frames are the hand-written pattern 0,1,1,1,0");
        check(cgl_phys2d_time_accum(&a) == 232u, "with 232/256 left -- the remainder, not a rounded-off piece");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 4) Positions follow the step count, exactly ==\n");
    /* ----------------------------------------------------------------------- */
    {
        const int16_t x0 = (int16_t)(160 * CGL_PHYS2D_ONE);
        const int16_t vx = (int16_t)(2 * CGL_PHYS2D_ONE);

        /* One body, no neighbours, half speed, 100 frames -> 50 sub-steps -> 100 px. */
        cgl_phys2d_reset(&a);
        (void)cgl_phys2d_add(&a, x0, (int16_t)(100 * CGL_PHYS2D_ONE), vx, 0, (int16_t)(6 * CGL_PHYS2D_ONE), 0u);
        cgl_phys2d_set_time_scale(&a, 128u);
        for (f = 0u; f < 100u; f++)
        {
            (void)cgl_phys2d_advance(&a);
        }
        printf("     x went %d -> %d (expected %d), in %u sub-steps\n",
               (int)(x0 >> 4), (int)(a.body[0].x >> 4), (int)((x0 + (50 * vx)) >> 4),
               (unsigned)a.step);
        check(a.step == 50u, "100 frames at scale 128 run exactly 50 sub-steps");
        check(a.body[0].x == (int16_t)(x0 + (50 * vx)),
              "and the body moved 50*vx -- there is no fractional position anywhere");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 5) Out-of-range scales are clamped and counted ==\n");
    /* ----------------------------------------------------------------------- */
    {
        uint32_t before = cgl_phys2d_time_clamped();

        cgl_phys2d_set_time_scale(&a, 1000u);
        check(cgl_phys2d_time_scale(&a) == (uint16_t)CGL_PHYS2D_TIME_ONE,
              "1000/256 is clamped to real time");
        check(cgl_phys2d_time_clamped() == (before + 1u), "and counted");
        cgl_phys2d_set_time_scale(&a, 65535u);
        check(cgl_phys2d_time_clamped() == (before + 2u), "0xFFFF too");
        cgl_phys2d_set_time_scale(&a, 256u);
        check(cgl_phys2d_time_clamped() == (before + 2u), "and real time itself is not a clamp");
        cgl_phys2d_set_time_scale(&a, 0u);
        check(cgl_phys2d_time_clamped() == (before + 2u), "nor is 0, the low end of the range");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 6) A rebuilt world does not start fractionally advanced ==\n");
    /* ----------------------------------------------------------------------- */
    {
        unsigned until_first = 0u;

        build(&a);
        cgl_phys2d_set_time_scale(&a, 128u);
        (void)cgl_phys2d_advance(&a); /* leaves 128/256 in the accumulator */
        check(cgl_phys2d_time_accum(&a) == 128u, "one frame at half speed leaves half a step in the accumulator");

        cgl_phys2d_reset(&a);
        check(cgl_phys2d_time_accum(&a) == 0u, "reset clears the accumulator (no carry across a rebuild)");
        check(cgl_phys2d_time_scale(&a) == (uint16_t)CGL_PHYS2D_TIME_ONE,
              "and puts the scale back to real time, so a static (zeroed) world is not silently frozen");

        cgl_phys2d_set_time_scale(&a, 128u);
        for (f = 0u; f < 4u; f++)
        {
            until_first++;
            if (cgl_phys2d_advance(&a) == 1u)
            {
                break;
            }
        }
        check(until_first == 2u, "so the first sub-step after a rebuild comes on the second frame, not the first");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 7) A time ramp, counted by the test's own accumulator ==\n");
    /* ----------------------------------------------------------------------- */
    {
        uint32_t expect = 0u;
        uint32_t acc = 0u;
        uint32_t total = 0u;

        build(&a); /* scale 256 down to 1 over 256 frames: "the world grinds to a halt" */
        for (f = 0u; f < 256u; f++)
        {
            const uint16_t s = (uint16_t)(256u - f);

            cgl_phys2d_set_time_scale(&a, s);
            total += (uint32_t)cgl_phys2d_advance(&a);
            acc += s;
            expect += acc / (uint32_t)CGL_PHYS2D_TIME_ONE;
            acc %= (uint32_t)CGL_PHYS2D_TIME_ONE;
        }
        printf("     256 frames ramping 256 -> 1 ran %u sub-steps (full speed would be 256)\n",
               (unsigned)a.step);
        check(total == expect && a.step == expect,
              "a varying scale is just a longer sum into the same accumulator: same answer, computed twice");
        check(a.step < 200u, "and it really is slower than real time (the ramp costs, it does not gain)");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 8) With the pool compiled out, the constraint API links and refuses ==\n");
    /* ----------------------------------------------------------------------- */
    {
        cgl_phys2d_spring_t s;
        uint32_t before = cgl_phys2d_spring_rejected();

        s.a = 0;
        s.b = 1;
        s.rest = (int16_t)(20 * CGL_PHYS2D_ONE);
        s.k_q8 = 256u;
        s.damp_q8 = 0u;
        s.flags = 0u;

        printf("     CGL_PHYS2D_MAX_SPRINGS = %d,  sizeof(cgl_phys2d_spring_t) = %u B\n",
               (int)CGL_PHYS2D_MAX_SPRINGS, (unsigned)sizeof(cgl_phys2d_spring_t));

        if (CGL_PHYS2D_MAX_SPRINGS == 0)
        {
            check(cgl_phys2d_spring_add(&a, &s) == -1,
                  "cgl_phys2d_spring_add() answers -1 instead of failing to link");
            check(cgl_phys2d_spring_count(&a) == 0u, "the live count stays 0");
            check(cgl_phys2d_spring_at(&a, 0u) == NULL, "and there is no slot to read");
            check(cgl_phys2d_spring_remove(&a, 0u) == false, "and nothing to remove");
            check(cgl_phys2d_spring_set(&a, 0u, &s) == false, "nor to rewrite");
            check(cgl_phys2d_spring_rejected() == (before + 2u),
                  "and the two refusals (add, set) are counted, so 'I set a spring and nothing moved' is a number");
        }
        else
        {
            check(true, "this build has a pool, so the refusals above are the spring test's business");
        }
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 9) With the capsule pool compiled out, that API links and refuses too ==\n");
    /* ----------------------------------------------------------------------- */
    {
        cgl_phys2d_capsule_t c;
        const uint32_t before = cgl_phys2d_capsule_rejected();

        c.x0 = (int16_t)(40 * CGL_PHYS2D_ONE);
        c.y0 = (int16_t)(40 * CGL_PHYS2D_ONE);
        c.x1 = (int16_t)(80 * CGL_PHYS2D_ONE);
        c.y1 = (int16_t)(40 * CGL_PHYS2D_ONE);
        c.r = (int16_t)(2 * CGL_PHYS2D_ONE);

        printf("     CGL_PHYS2D_MAX_CAPSULES = %d,  sizeof(cgl_phys2d_capsule_t) = %u B\n",
               (int)CGL_PHYS2D_MAX_CAPSULES, (unsigned)sizeof(cgl_phys2d_capsule_t));

        if (CGL_PHYS2D_MAX_CAPSULES == 0)
        {
            check(cgl_phys2d_capsule_add(&a, &c) == -1,
                  "cgl_phys2d_capsule_add() answers -1 instead of failing to link");
            check(cgl_phys2d_capsule_count(&a) == 0u, "the live count stays 0");
            check(cgl_phys2d_capsule_at(&a, 0u) == NULL, "and there is no slot to read");
            check(cgl_phys2d_capsule_remove(&a, 0u) == false, "and nothing to remove");
            check(cgl_phys2d_capsule_set(&a, 0u, &c) == false, "nor to rewrite");
            check(cgl_phys2d_capsule_rejected() == (before + 2u),
                  "and the two refusals (add, set) are counted, so 'I built a wall and nothing stopped' is a number");
        }
        else
        {
            check(true, "this build has a pool, so the refusals above are the capsule test's business");
        }
    }

    printf("\n%s (%d failing check(s))\n", (s_fails == 0) ? "PASS" : "FAIL", s_fails);
    return (s_fails == 0) ? 0 : 1;
}
