// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    phys2d_spring_host_test.c
  * @brief   PC-side test: distance constraints in `cgl_phys2d`.
  *
  *  Why it compiles its own copy of the module
  *  ------------------------------------------
  *  The constraint pool is a **compile-time** knob (`CGL_PHYS2D_MAX_SPRINGS`,
  *  default 0 = the whole pass is compiled out), and it changes the layout of
  *  `cgl_phys2d_t`. Mixing the two layouts in one binary would be undefined
  *  behaviour, so this test owns a copy of `src/ext/cgl_phys2d.c` built with the
  *  pool on, exactly like `user_storage_test` owns one built with caller storage.
  *  `phys2d_time_test` is the other half of the pair: it links `cytgl_ext`, i.e. the
  *  **default** configuration, and checks that the constraint API still links there
  *  and refuses with a counter.
  *
  *  The claims, and why a screenshot cannot make them
  *  ------------------------------------------------
  *  1. an inert spring (k = 0, no damping) is **byte-identical** to no spring. A soft
  *     force that is "too small to see" is still a bug: it is a non-zero impulse
  *     accumulated 60 times a second.
  *  2. the stiffness is a property of the **constraint**, not of the pair: the same
  *     spring between an anchor and a body produces a *bit-identical relative*
  *     trajectory to the same spring between two bodies. That is the property the
  *     inverse-mass split (and only that split) buys, and it is the property that
  *     makes one stability bound true instead of two.
  *  3. a rigid link holds its length to within a Q12.4 unit **in one pass**, does not
  *     move the kinematic end by a single byte, and is a byte-for-byte no-op when it
  *     is already satisfied.
  *  4. a link survives a collision for the step it is solved in (it runs after the
  *     contact solve, on purpose).
  *  5. a constraint whose far end has been culled at the domain edge is **skipped**,
  *     so it cannot drag a live body towards a body that has left the world.
  *  6. two coincident bodies with a spring are skipped rather than divided by zero,
  *     and the resulting step is identical to one with no spring at all.
  *  7. `CGL_PHYS2D_MAX_VELOCITY` is never exceeded, however silly the stiffness.
  *  8. validation is a refusal **and a counter** (self-spring, bad index, negative
  *     rest length, full pool), and a freed slot is reused.
  *
  *    ctest --test-dir build/host -R phys2d_spring --output-on-failure
  ******************************************************************************
  */
#include <stdio.h>
#include <string.h>
#include <stdbool.h>

#include <ext/cgl_phys2d.h>

_Static_assert(CGL_PHYS2D_MAX_SPRINGS > 0,
               "phys2d_spring_host_test must be built with -DCGL_PHYS2D_MAX_SPRINGS>0");

/** World centre, px. Everything is placed relative to it so nothing is ever culled. */
#define CXX (160 * CGL_PHYS2D_ONE)
#define CYY (100 * CGL_PHYS2D_ONE)
/** Body radius, px. Two bodies therefore touch at 12 px; every rest length below is
    comfortably larger, so a contact never muddies a constraint measurement. */
#define RAD (6 * CGL_PHYS2D_ONE)

static int s_fails = 0;

static void check(bool ok, const char *what)
{
    printf("  [%s] %s\n", ok ? " OK " : "FAIL", what);
    if (!ok)
    {
        s_fails++;
    }
}

/** A spring with pixel-denominated bits, so the test reads as physics and not as Q12.4. */
static cgl_phys2d_spring_t mk(int16_t a, int16_t b, int rest_px, uint16_t k_q8,
                              uint8_t damp_q8, uint8_t flags)
{
    cgl_phys2d_spring_t s;

    s.a = a;
    s.b = b;
    s.rest = (int16_t)(rest_px * CGL_PHYS2D_ONE);
    s.k_q8 = k_q8;
    s.damp_q8 = damp_q8;
    s.flags = flags;
    return s;
}

/** Add a spring straight from pixel-denominated arguments (`mk` plus the call). */
static int add_spring(cgl_phys2d_t *w, int16_t a, int16_t b, int rest_px,
                      uint16_t k_q8, uint8_t damp_q8, uint8_t flags)
{
    const cgl_phys2d_spring_t s = mk(a, b, rest_px, k_q8, damp_q8, flags);

    return cgl_phys2d_spring_add(w, &s);
}

static int32_t d2_of(const cgl_phys2d_body_t *a, const cgl_phys2d_body_t *b)
{
    const int32_t dx = (int32_t)b->x - (int32_t)a->x;
    const int32_t dy = (int32_t)b->y - (int32_t)a->y;

    return (dx * dx) + (dy * dy);
}

/** The test's own integer square root, so a distance can be reported in Q12.4 units
    without borrowing the module's (and without linking anything). */
static int32_t isqrt32(int32_t n)
{
    int32_t x;
    int32_t y;

    if (n <= 0)
    {
        return 0;
    }
    x = n;
    y = (x + 1) / 2;
    while (y < x)
    {
        x = y;
        y = (x + (n / x)) / 2;
    }
    return x;
}

static bool same(const cgl_phys2d_t *a, const cgl_phys2d_t *b)
{
    if ((a->count != b->count) || (a->step != b->step))
    {
        return false;
    }
    return memcmp(a->body, b->body, (size_t)a->count * sizeof(cgl_phys2d_body_t)) == 0;
}

/** Kinematic anchor at the world centre, one dynamic body `ox,oy` px away. */
static void build_anchor_pair(cgl_phys2d_t *w, int ox_px, int oy_px, int16_t bvx, int16_t bvy)
{
    cgl_phys2d_reset(w);
    (void)cgl_phys2d_add(w, CXX, CYY, 0, 0, RAD, CGL_PHYS2D_FLAG_KINEMATIC);
    (void)cgl_phys2d_add(w, (int16_t)(CXX + (ox_px * CGL_PHYS2D_ONE)),
                         (int16_t)(CYY + (oy_px * CGL_PHYS2D_ONE)), bvx, bvy, RAD, 0u);
}

/** Two dynamic bodies the same distance apart, carrying the same **relative**
    velocity as `build_anchor_pair()`'s single moving end. The halves are exact
    because every relative velocity the tests use is even. */
static void build_dyn_pair(cgl_phys2d_t *w, int ox_px, int oy_px, int16_t rvx, int16_t rvy)
{
    cgl_phys2d_reset(w);
    (void)cgl_phys2d_add(w, CXX, CYY, (int16_t)(-rvx / 2), (int16_t)(-rvy / 2), RAD, 0u);
    (void)cgl_phys2d_add(w, (int16_t)(CXX + (ox_px * CGL_PHYS2D_ONE)),
                         (int16_t)(CYY + (oy_px * CGL_PHYS2D_ONE)),
                         (int16_t)(rvx / 2), (int16_t)(rvy / 2), RAD, 0u);
}

int main(void)
{
    cgl_phys2d_t a;
    cgl_phys2d_t b;
    int i;

    printf("=== cgl_phys2d: distance constraints (springs) ===\n");
    printf("pool = %d springs,  sizeof(cgl_phys2d_spring_t) = %u B,  sizeof(cgl_phys2d_t) = %u B\n",
           (int)CGL_PHYS2D_MAX_SPRINGS, (unsigned)sizeof(cgl_phys2d_spring_t),
           (unsigned)sizeof(cgl_phys2d_t));
    printf("max velocity = %d/%d px/step\n\n", (int)CGL_PHYS2D_MAX_VELOCITY, (int)CGL_PHYS2D_ONE);

    /* ----------------------------------------------------------------------- */
    printf("== 1) Validation: a refusal is a number, and a freed slot is reused ==\n");
    /* ----------------------------------------------------------------------- */
    {
        cgl_phys2d_spring_t s;
        const uint32_t before = cgl_phys2d_spring_rejected();
        int slot;

        build_anchor_pair(&a, 40, 0, 0, 0);
        s = mk(0, 1, 24, 64u, 0u, 0u);
        check(cgl_phys2d_spring_count(&a) == 0u, "a reset world has no constraints");

        slot = cgl_phys2d_spring_add(&a, &s);
        check(slot == 0, "the first spring takes slot 0");
        check(cgl_phys2d_spring_count(&a) == 1u, "and is counted");
        check(cgl_phys2d_spring_rejected() == before, "with nothing rejected");

        check(add_spring(&a, 1, 1, 24, 64u, 0u, 0u) == -1,
              "a spring from a body to itself is refused");
        check(add_spring(&a, 0, 9, 24, 64u, 0u, 0u) == -1,
              "a body index past `count` is refused (bodies first, constraints second)");
        check(add_spring(&a, 0, 1, -1, 64u, 0u, 0u) == -1,
              "a negative rest length is refused rather than read as slack");
        check(cgl_phys2d_spring_rejected() == (before + 3u), "and all three are counted");
        check(cgl_phys2d_spring_count(&a) == 1u, "while the live count is untouched");

        /* Fill the pool, then check the overflow refusal. */
        {
            int added = 0;
            int j;

            for (j = 0; j < (int)CGL_PHYS2D_MAX_SPRINGS + 2; j++)
            {
                if (add_spring(&a, 0, 1, 24 + j, 64u, 0u, 0u) >= 0)
                {
                    added++;
                }
            }
            printf("     pool %d: added %d after the first, then the pool was full\n",
                   (int)CGL_PHYS2D_MAX_SPRINGS, added);
            check(added == ((int)CGL_PHYS2D_MAX_SPRINGS - 1),
                  "a full pool refuses the rest (and they are counted)");
            check(cgl_phys2d_spring_count(&a) == (uint16_t)CGL_PHYS2D_MAX_SPRINGS,
                  "and the live count is exactly the pool");
        }

        /* The freed slot must come back: that is the whole point of a pool. */
        check(cgl_phys2d_spring_remove(&a, 3u), "slot 3 can be freed");
        check(cgl_phys2d_spring_at(&a, 3u) == NULL, "and reads back as empty");
        check(cgl_phys2d_spring_count(&a) == ((uint16_t)CGL_PHYS2D_MAX_SPRINGS - 1u), "with the count down by one");
        check(add_spring(&a, 0, 1, 24, 64u, 0u, 0u) == 3, "and the next add takes it back");
        {
            const uint32_t settled = cgl_phys2d_spring_rejected();

            check(!cgl_phys2d_spring_remove(&a, 99u), "freeing a slot that does not exist is false, not a refusal");
            check(cgl_phys2d_spring_rejected() == settled,
                  "so the refusal counter did not move for it either");
        }
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 2) An inert spring is byte-identical to no spring ==\n");
    /* ----------------------------------------------------------------------- */
    {
        bool identical = true;

        build_anchor_pair(&a, 40, 0, 0, 0);
        build_anchor_pair(&b, 40, 0, 0, 0);
        (void)add_spring(&a, 0, 1, 24, 0u, 0u, 0u); /* k = 0, no damping */
        for (i = 0; i < 30; i++)
        {
            cgl_phys2d_step(&a);
            cgl_phys2d_step(&b);
            if (!same(&a, &b))
            {
                identical = false;
                break;
            }
        }
        check(identical, "30 steps with a k=0 spring are byte-identical to 30 steps without one");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 3) Below the velocity ceiling, stiffness is a property of the constraint ==\n");
    /* ----------------------------------------------------------------------- */
    /* The same relative configuration, once with the far end anchored and once with
       it free. The **relative** trajectory agrees bit for bit: that is what the
       `drel - share_a` split buys, and a plain "divide each end by its own inverse
       mass" would not (two truncated divisions do not add up to the total).
     *
       The one place it cannot agree is the velocity ceiling, and that is worth
       stating rather than hiding: `CGL_PHYS2D_MAX_VELOCITY` is a bound on each
       **body**, and a two-body spring splits the same relative speed into two
       halves -- so the two-body pair has twice the relative headroom of an anchored
       one. The test therefore also tracks the peak speed and asserts that nothing
       ever reached the ceiling, which turns "bit-identical" into a claim with a
       checked precondition instead of a claim that quietly holds only sometimes. */
    {
        static int32_t sa[400];
        static int32_t sb[400];
        int n;
        bool identical = true;
        int32_t peak = 0;

        /* k = 16 (a quarter-period of ~25 steps) with a 24 px stretch: the peak
           relative speed comes out near 96/256 px per step, comfortably inside the
           ceiling, so the comparison is made in the unclamped regime. */
        build_anchor_pair(&a, 48, 0, 0, 0);
        build_dyn_pair(&b, 48, 0, 0, 0);
        (void)add_spring(&a, 0, 1, 24, 16u, 0u, 0u);
        (void)add_spring(&b, 0, 1, 24, 16u, 0u, 0u);

        for (n = 0; n < 400; n++)
        {
            uint16_t k;

            sa[n] = d2_of(&a.body[0], &a.body[1]);
            sb[n] = d2_of(&b.body[0], &b.body[1]);
            for (k = 0u; k < a.count; k++)
            {
                const int32_t vx = (a.body[k].vx < 0) ? -(int32_t)a.body[k].vx : (int32_t)a.body[k].vx;
                const int32_t vy = (a.body[k].vy < 0) ? -(int32_t)a.body[k].vy : (int32_t)a.body[k].vy;

                if (vx > peak) { peak = vx; }
                if (vy > peak) { peak = vy; }
            }
            for (k = 0u; k < b.count; k++)
            {
                const int32_t vx = (b.body[k].vx < 0) ? -(int32_t)b.body[k].vx : (int32_t)b.body[k].vx;
                const int32_t vy = (b.body[k].vy < 0) ? -(int32_t)b.body[k].vy : (int32_t)b.body[k].vy;

                if (vx > peak) { peak = vx; }
                if (vy > peak) { peak = vy; }
            }
            cgl_phys2d_step(&a);
            cgl_phys2d_step(&b);
        }
        for (n = 0; n < 400; n++)
        {
            if (sa[n] != sb[n])
            {
                identical = false;
                printf("     first divergence at step %d: %d vs %d (Q24.8 px^2)\n", n, sa[n], sb[n]);
                break;
            }
        }
        printf("     peak body speed %d/%d px/step over the 400 steps\n",
               (int)(peak >> 4), (int)CGL_PHYS2D_ONE);
        check(peak < (int32_t)CGL_PHYS2D_MAX_VELOCITY,
              "no body reached the velocity ceiling, so the comparison is in the unclamped regime");
        check(identical, "an anchor spring and a two-body spring give the same distance sequence, exactly");
        printf("     (anchor %d..%d px, two-body %d..%d px, 400 steps)\n",
               (int)(isqrt32(sa[0]) >> 4), (int)(isqrt32(sa[399]) >> 4),
               (int)(isqrt32(sb[0]) >> 4), (int)(isqrt32(sb[399]) >> 4));
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 4) A soft spring pulls, the anchor never moves, and it rings or settles ==\n");
    /* ----------------------------------------------------------------------- */
    {
        const int32_t rest_q4 = 24 * CGL_PHYS2D_ONE;
        int32_t prev;
        bool monotone = true;
        bool crossed = false;

        build_anchor_pair(&a, 32, 0, 0, 0);
        /* k = 16 (a quarter-period of ~25 steps) so that "every step shrinks the
           distance" is a statement about the approach and not about the crossing. */
        (void)add_spring(&a, 0, 1, 24, 16u, 0u, 0u);

        prev = d2_of(&a.body[0], &a.body[1]);
        for (i = 0; i < 6; i++)
        {
            cgl_phys2d_step(&a);
            if (d2_of(&a.body[0], &a.body[1]) >= prev)
            {
                monotone = false;
            }
            prev = d2_of(&a.body[0], &a.body[1]);
        }
        check(monotone, "k=16, stretched from 32 px to a 24 px rest: the distance shrinks every step");
        check(a.body[0].x == CXX && a.body[0].y == CYY && a.body[0].vx == 0 && a.body[0].vy == 0,
              "and the kinematic end has not been moved by a single unit");

        /* Undamped it must overshoot the rest length (that is what "rings" means). */
        build_anchor_pair(&a, 32, 0, 0, 0);
        (void)add_spring(&a, 0, 1, 24, 64u, 0u, 0u);
        for (i = 0; i < 40; i++)
        {
            cgl_phys2d_step(&a);
            if (isqrt32(d2_of(&a.body[0], &a.body[1])) < rest_q4)
            {
                crossed = true;
            }
        }
        check(crossed, "undamped, it overshoots the rest length (a spring, not a lerp)");

        /* Damped it has to arrive, and stay. */
        build_anchor_pair(&a, 32, 0, 0, 0);
        (void)add_spring(&a, 0, 1, 24, 64u, 64u, 0u);
        for (i = 0; i < 200; i++)
        {
            cgl_phys2d_step(&a);
        }
        {
            const int32_t d = isqrt32(d2_of(&a.body[0], &a.body[1]));

            printf("     damped: settled at %d/%d px (rest 24)\n", (int)(d >> 4), (int)CGL_PHYS2D_ONE);
            check((d >= (rest_q4 - CGL_PHYS2D_ONE)) && (d <= (rest_q4 + CGL_PHYS2D_ONE)),
                  "with 25 % damping it settles on the rest length, within one unit (1/16 px)");
        }
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 5) A rigid link: exact, immediate, and a no-op when already satisfied ==\n");
    /* ----------------------------------------------------------------------- */
    {
        bool identical = true;
        int32_t d;

        /* rest == the distance *exactly* (40 px is a Pythagorean-free axis offset, so
           d2 is a perfect square and `d == rest` bit for bit). */
        build_anchor_pair(&a, 40, 0, 0, 0);
        build_anchor_pair(&b, 40, 0, 0, 0);
        (void)add_spring(&a, 0, 1, 40, 0u, 0u, CGL_PHYS2D_SPRING_RIGID);
        for (i = 0; i < 10; i++)
        {
            cgl_phys2d_step(&a);
            cgl_phys2d_step(&b);
            if (!same(&a, &b))
            {
                identical = false;
                break;
            }
        }
        check(identical, "a satisfied rigid link is a byte-for-byte no-op over 10 steps");

        /* Now an unsatisfied one: it must be satisfied after a single pass. */
        build_anchor_pair(&a, 56, 0, 0, 0);
        (void)add_spring(&a, 0, 1, 24, 0u, 0u, CGL_PHYS2D_SPRING_RIGID);
        cgl_phys2d_step(&a);
        d = isqrt32(d2_of(&a.body[0], &a.body[1]));
        printf("     56 px -> %d/%d px in one step (rest 24)\n", (int)(d >> 4), (int)CGL_PHYS2D_ONE);
        check((d >= ((24 * CGL_PHYS2D_ONE) - 1)) && (d <= ((24 * CGL_PHYS2D_ONE) + 1)),
              "one pass puts a 56 px link onto its 24 px rest length (Q12.4 exactness, +/- the Q8 normal)");
        check(a.body[0].x == CXX && a.body[0].y == CYY,
              "and once again the kinematic end did not move");
    }

    /* The relative trajectory of a rigid link is also pair-independent. */
    {
        static int32_t sa[300];
        static int32_t sb[300];
        int n;
        bool identical = true;

        build_anchor_pair(&a, 32, 0, 0, (int16_t)(2 * CGL_PHYS2D_ONE));
        build_dyn_pair(&b, 32, 0, 0, (int16_t)(2 * CGL_PHYS2D_ONE));
        (void)add_spring(&a, 0, 1, 24, 0u, 0u, CGL_PHYS2D_SPRING_RIGID);
        (void)add_spring(&b, 0, 1, 24, 0u, 0u, CGL_PHYS2D_SPRING_RIGID);
        for (n = 0; n < 300; n++)
        {
            sa[n] = d2_of(&a.body[0], &a.body[1]);
            sb[n] = d2_of(&b.body[0], &b.body[1]);
            cgl_phys2d_step(&a);
            cgl_phys2d_step(&b);
        }
        for (n = 0; n < 300; n++)
        {
            if (sa[n] != sb[n])
            {
                identical = false;
                break;
            }
        }
        check(identical, "and a rigid link between two bodies holds the same length as one to an anchor");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 6) A dumbbell: a rigid link swings without losing its radius ==\n");
    /* ----------------------------------------------------------------------- */
    {
        int32_t dmin = 1 << 20;
        int32_t dmax = 0;
        int32_t ymin = 1 << 20;
        int32_t ymax = -(1 << 20);
        bool round = false;

        /* An anchor with a 40 px link, and a tangential 2 px/step: it should orbit. */
        build_anchor_pair(&a, 40, 0, 0, (int16_t)(2 * CGL_PHYS2D_ONE));
        (void)add_spring(&a, 0, 1, 40, 0u, 0u, CGL_PHYS2D_SPRING_RIGID);
        for (i = 0; i < 400; i++)
        {
            const int32_t d = isqrt32(d2_of(&a.body[0], &a.body[1]));

            if (d < dmin) { dmin = d; }
            if (d > dmax) { dmax = d; }
            if (a.body[1].y < ymin) { ymin = a.body[1].y; }
            if (a.body[1].y > ymax) { ymax = a.body[1].y; }
            cgl_phys2d_step(&a);
        }
        printf("     radius %d..%d px over 400 steps (rest 40); y swept %d..%d px\n",
               (int)(dmin >> 4), (int)(dmax >> 4), (int)(ymin >> 4), (int)(ymax >> 4));

        /* The radius must not creep: a "link" that slowly becomes a rope is the
           failure mode a positional solve exists to prevent. */
        check((dmin >= (38 * CGL_PHYS2D_ONE)) && (dmax <= (42 * CGL_PHYS2D_ONE)),
              "the radius stays within 2 px of 40 over 400 steps (no creep)");
        if ((ymax > (CYY + (30 * CGL_PHYS2D_ONE))) && (ymin < (CYY - (30 * CGL_PHYS2D_ONE))))
        {
            round = true;
        }
        check(round, "and it really went around: y swept more than 30 px on both sides of the anchor");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 7) A link survives a collision for the step it is solved in ==\n");
    /* ----------------------------------------------------------------------- */
    {
        int32_t d;

        build_anchor_pair(&a, 56, 0, 0, 0);
        /* A third body sitting exactly where the linked one is: the solver will push
           them apart, and the rigid pass runs *after* it precisely so that the link
           is what the step ends on. */
        (void)cgl_phys2d_add(&a, (int16_t)(CXX + (56 * CGL_PHYS2D_ONE)), CYY,
                             (int16_t)(-2 * CGL_PHYS2D_ONE), 0, RAD, 0u);
        (void)add_spring(&a, 0, 1, 24, 0u, 0u, CGL_PHYS2D_SPRING_RIGID);
        cgl_phys2d_step(&a);

        d = isqrt32(d2_of(&a.body[0], &a.body[1]));
        printf("     after being shoved by a third body: %d/%d px (rest 24)\n",
               (int)(d >> 4), (int)CGL_PHYS2D_ONE);
        check((d >= ((24 * CGL_PHYS2D_ONE) - 2)) && (d <= ((24 * CGL_PHYS2D_ONE) + 2)),
              "the link is satisfied at the end of the step: the projection runs after the solver");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 8) Degenerate and culled cases are skipped, not crashed on ==\n");
    /* ----------------------------------------------------------------------- */
    {
        bool identical = true;
        int32_t before_x;

        /* Coincident bodies: `d2 == 0`, so the spring has no direction. It must be
           skipped entirely -- and for that one step the whole world must equal a
           world with no spring at all, because the only thing left acting is the
           contact solver. (One step, not five: the solver separates them, and from
           the next step on a real constraint would have something to pull on.) */
        build_anchor_pair(&a, 0, 0, 0, 0);
        build_anchor_pair(&b, 0, 0, 0, 0);
        (void)add_spring(&a, 0, 1, 24, 256u, 128u, 0u);
        cgl_phys2d_step(&a);
        cgl_phys2d_step(&b);
        identical = same(&a, &b);
        check(identical, "a spring between two coincident bodies is a no-op (no direction, no division)");
        check(a.body[1].x != a.body[0].x, "and the contact solver, not the spring, is what separated them");

        /* A far end that leaves the world is culled, and then the constraint is
           skipped: the live end must not be dragged after it. */
        build_dyn_pair(&b, 40, 0, 0, 0);
        (void)add_spring(&b, 0, 1, 24, 256u, 0u, 0u);
        b.body[1].x = (int16_t)(500 * CGL_PHYS2D_ONE); /* out of the domain: it will be culled */
        cgl_phys2d_step(&b);
        check((b.body[1].flags & CGL_PHYS2D_FLAG_ACTIVE) == 0u, "the far end is culled at the domain edge");
        check(b.body[1].vx == 0 && b.body[1].vy == 0, "and its velocity is zeroed by the cull");
        b.body[0].vx = 0;
        b.body[0].vy = 0;
        b.body[0].z = 0;
        b.body[0].vz = 0;
        before_x = b.body[0].x;
        for (i = 0; i < 20; i++)
        {
            b.body[0].vx = 0; /* hold it still, so the only thing that could move it is the spring */
            b.body[0].vy = 0;
            b.body[0].z = 0;
            b.body[0].vz = 0;
            cgl_phys2d_step(&b);
        }
        check(b.body[0].x == before_x,
              "and the live end is not dragged towards a body that has left the world");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 9) However silly the stiffness, the velocity ceiling holds ==\n");
    /* ----------------------------------------------------------------------- */
    {
        int32_t worst = 0;
        int32_t peak = 0;
        bool ok = true;

        build_anchor_pair(&a, 100, 0, 0, 0); /* 100 px from a 24 px rest: a 76 px stretch */
        (void)add_spring(&a, 0, 1, 24, 4000u, 0u, 0u); /* far past the stable bound */
        for (i = 0; i < 300; i++)
        {
            uint16_t k;
            int32_t d;

            cgl_phys2d_step(&a);
            for (k = 0u; k < a.count; k++)
            {
                const int32_t vx = (a.body[k].vx < 0) ? -(int32_t)a.body[k].vx : (int32_t)a.body[k].vx;
                const int32_t vy = (a.body[k].vy < 0) ? -(int32_t)a.body[k].vy : (int32_t)a.body[k].vy;

                if (vx > worst) { worst = vx; }
                if (vy > worst) { worst = vy; }
                if ((vx > (int32_t)CGL_PHYS2D_MAX_VELOCITY) || (vy > (int32_t)CGL_PHYS2D_MAX_VELOCITY))
                {
                    ok = false;
                }
            }
            d = isqrt32(d2_of(&a.body[0], &a.body[1]));
            if (d > peak) { peak = d; }
        }
        printf("     k=4000 on a 76 px stretch: peak velocity %d/%d px/step, peak distance %d px\n",
               (int)(worst >> 4), (int)CGL_PHYS2D_ONE, (int)(peak >> 4));
        check(ok, "300 steps of an unstable spring never exceed CGL_PHYS2D_MAX_VELOCITY");
    }

    /* The stable side of the bound: k_q8 = 256 (k = 1.0, the bound is 1024) must not
       grow. An amplitude measured over 500 steps is the cheapest way to say that. */
    {
        int32_t first = 0;
        int32_t peak = 0;

        build_anchor_pair(&a, 32, 0, 0, 0);
        (void)add_spring(&a, 0, 1, 24, 256u, 0u, 0u);
        for (i = 0; i < 500; i++)
        {
            const int32_t s = isqrt32(d2_of(&a.body[0], &a.body[1])) - (24 * CGL_PHYS2D_ONE);

            if (s > peak) { peak = s; }
            if (i == 0) { first = s; }
            cgl_phys2d_step(&a);
        }
        printf("     k=256, 8 px initial stretch: first %d/16 px, peak over 500 steps %d/16 px\n",
               (int)first, (int)peak);
        check(peak <= (first + (CGL_PHYS2D_ONE / 2)),
              "k_q8 = 256 is inside the stable bound: the amplitude does not grow over 500 steps");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 10) Determinism: the same world twice, and reset really clears ==\n");
    /* ----------------------------------------------------------------------- */
    {
        bool identical = true;

        build_dyn_pair(&a, 40, 20, (int16_t)(CGL_PHYS2D_ONE), 0);
        build_dyn_pair(&b, 40, 20, (int16_t)(CGL_PHYS2D_ONE), 0);
        (void)add_spring(&a, 0, 1, 24, 96u, 32u, 0u);
        (void)add_spring(&b, 0, 1, 24, 96u, 32u, 0u);
        for (i = 0; i < 100; i++)
        {
            cgl_phys2d_step(&a);
            cgl_phys2d_step(&b);
            if (!same(&a, &b))
            {
                identical = false;
                break;
            }
        }
        check(identical, "two worlds with the same spring are byte-identical after 100 steps");

        cgl_phys2d_reset(&a);
        check(cgl_phys2d_spring_count(&a) == 0u, "reset clears the constraint pool");
        check(cgl_phys2d_spring_at(&a, 0u) == NULL, "and every slot reads back as free");
    }

    printf("\n%s (%d failing check(s))\n", (s_fails == 0) ? "PASS" : "FAIL", s_fails);
    return (s_fails == 0) ? 0 : 1;
}
