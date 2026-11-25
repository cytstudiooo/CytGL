// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    phys2d_capsule_host_test.c
  * @brief   PC-side test: static capsules (barriers) in `cgl_phys2d`.
  *
  *  Why it compiles its own copy of the module
  *  ------------------------------------------
  *  The capsule pool is a **compile-time** knob (`CGL_PHYS2D_MAX_CAPSULES`,
  *  default 0 = the whole pass is compiled out) and it changes the layout of
  *  `cgl_phys2d_t`. Mixing the two layouts in one binary would be undefined
  *  behaviour, so this test owns a copy of `src/ext/cgl_phys2d.c` built with the
  *  pool on -- exactly like `phys2d_spring_test` and `user_storage_test`. The other
  *  half of the pair (the API refusing with a counter where the pool is absent) is
  *  `phys2d_time_test`, which links the default configuration.
  *
  *  The claims, and why they are not photographs
  *  -------------------------------------------
  *  1. a body driven at the **middle** of a segment stops at exactly
  *     `body.r + capsule.r` from the line, and its normal velocity is exactly zero
  *     (no restitution) while its **tangential** velocity is untouched (no
  *     friction). Both halves are asserted as equalities, so a solver that adds a
  *     little bounce or a little drag cannot pass.
  *  2. the three branches of "closest point on a segment" are distinguished by
  *     *where the body ends up*, not by reading the code: near an end the body is
  *     pushed along the segment's axis, in the middle along its perpendicular.
  *  3. a **zero-length** capsule is byte-for-byte a *kinematic circle* of the same
  *     radius. That is a strong claim -- it says the wall path and the previously
  *     tested circle solver algebra agree, impulse for impulse -- and it is cheap to
  *     make because the two are the same computation with a different origin.
  *  4. a capsule that no body can reach (the AABB reject) changes the simulation by
  *     **not one byte** over 100 steps. "Off-screen costs nothing" has to mean
  *     nothing.
  *  5. a kinematic body is not pushed by a wall: it is the thing that does the
  *     pushing in this world, and a wall that bounced the wrecking ball would make
  *     every level's layout a trap.
  *  6. in a closed box of four capsules, **no body is ever inside a wall at the end
  *     of any step** -- checked every step, not just at the end -- and none of them
  *     escapes the box. This is the one that would catch a solver that resolves a
  *     pair twice, or pushes with a normal that is not a unit vector.
  *  7. validation is a refusal **and a counter** (negative radius, oversized radius,
  *     coordinate out of range, full pool), and a freed slot comes back.
  *
  *    ctest --test-dir build/host -R phys2d_capsule --output-on-failure
  ******************************************************************************
  */
#include <stdio.h>
#include <string.h>
#include <stdbool.h>

#include <ext/cgl_phys2d.h>

_Static_assert(CGL_PHYS2D_MAX_CAPSULES > 0,
               "phys2d_capsule_host_test must be built with -DCGL_PHYS2D_MAX_CAPSULES>0");

/** World centre, px. */
#define CXX (160 * CGL_PHYS2D_ONE)
#define CYY (100 * CGL_PHYS2D_ONE)
/** The body radius every scene below uses unless it says otherwise (6 px). */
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

/** A capsule written in pixels, so the scenes read as geometry. */
static cgl_phys2d_capsule_t cap_px(int x0, int y0, int x1, int y1, int r)
{
    cgl_phys2d_capsule_t c;

    c.x0 = (int16_t)(x0 * CGL_PHYS2D_ONE);
    c.y0 = (int16_t)(y0 * CGL_PHYS2D_ONE);
    c.x1 = (int16_t)(x1 * CGL_PHYS2D_ONE);
    c.y1 = (int16_t)(y1 * CGL_PHYS2D_ONE);
    c.r = (int16_t)(r * CGL_PHYS2D_ONE);
    return c;
}

static int add_cap(cgl_phys2d_t *w, int x0, int y0, int x1, int y1, int r)
{
    const cgl_phys2d_capsule_t c = cap_px(x0, y0, x1, y1, r);

    return cgl_phys2d_capsule_add(w, &c);
}

/**
 * The distance from a point to a capsule's **segment**, Q12.4, computed here and
 * not by the module (it is the specification the module is being held to). It is a
 * plain restatement of "nearest feature wins", which is the property under test.
 */
static int32_t dist_q4(int32_t px, int32_t py, const cgl_phys2d_capsule_t *c)
{
    const int32_t dx = (int32_t)c->x1 - (int32_t)c->x0;
    const int32_t dy = (int32_t)c->y1 - (int32_t)c->y0;
    const int32_t len2 = (dx * dx) + (dy * dy);
    const int32_t qx = px - (int32_t)c->x0;
    const int32_t qy = py - (int32_t)c->y0;

    if (len2 == 0)
    {
        return isqrt32((qx * qx) + (qy * qy));
    }
    {
        const int32_t dot = (qx * dx) + (qy * dy);

        if (dot <= 0)
        {
            return isqrt32((qx * qx) + (qy * qy));
        }
        if (dot >= len2)
        {
            const int32_t rx = px - (int32_t)c->x1;
            const int32_t ry = py - (int32_t)c->y1;

            return isqrt32((rx * rx) + (ry * ry));
        }
        {
            const int32_t cross = (dx * qy) - (dy * qx);
            const int32_t len = isqrt32(len2);

            return (cross < 0) ? ((-cross) / len) : (cross / len);
        }
    }
}

static bool same(const cgl_phys2d_t *a, const cgl_phys2d_t *b)
{
    if ((a->count != b->count) || (a->step != b->step))
    {
        return false;
    }
    return memcmp(a->body, b->body, (size_t)a->count * sizeof(cgl_phys2d_body_t)) == 0;
}

/** The module's own distance, read back through the public struct -- so a scene can
    assert "this body is exactly on this capsule's surface" without re-deriving it. */
static int32_t gap_q4(const cgl_phys2d_body_t *b, const cgl_phys2d_capsule_t *c)
{
    return dist_q4(b->x, b->y, c) - ((int32_t)b->r + (int32_t)c->r);
}

int main(void)
{
    cgl_phys2d_t a;
    cgl_phys2d_t b;
    int i;

    printf("=== cgl_phys2d: static capsules (barriers) ===\n");
    printf("pool = %d capsules,  sizeof(cgl_phys2d_capsule_t) = %u B,  sizeof(cgl_phys2d_t) = %u B\n",
           (int)CGL_PHYS2D_MAX_CAPSULES, (unsigned)sizeof(cgl_phys2d_capsule_t),
           (unsigned)sizeof(cgl_phys2d_t));
    printf("coordinate limit = +-%d Q4 (+-%d px), max radius = %d px\n\n",
           (int)CGL_PHYS2D_CAPSULE_LIMIT_Q4, (int)(CGL_PHYS2D_CAPSULE_LIMIT_Q4 >> 4),
           (int)(CGL_PHYS2D_CAPSULE_MAX_R_Q4 >> 4));

    /* ----------------------------------------------------------------------- */
    printf("== 1) Validation: a refusal is a number, and a freed slot is reused ==\n");
    /* ----------------------------------------------------------------------- */
    {
        const uint32_t before = cgl_phys2d_capsule_rejected();
        cgl_phys2d_capsule_t c;
        int slot;
        int added = 0;
        int j;

        cgl_phys2d_reset(&a);
        check(cgl_phys2d_capsule_count(&a) == 0u, "a reset world has no barriers");
        check(cgl_phys2d_capsule_rejected() == before, "and nothing has been refused yet");

        slot = add_cap(&a, 120, 100, 200, 100, 8);
        check(slot == 0, "the first capsule takes slot 0");
        check(cgl_phys2d_capsule_count(&a) == 1u, "and is counted");
        check(cgl_phys2d_capsule_at(&a, 0u) != NULL, "and reads back");

        c = cap_px(120, 100, 200, 100, -1);
        check(cgl_phys2d_capsule_add(&a, &c) == -1,
              "a negative radius is refused (it is the free-slot marker)");
        c = cap_px(120, 100, 200, 100, (CGL_PHYS2D_CAPSULE_MAX_R_Q4 >> 4) + 1);
        check(cgl_phys2d_capsule_add(&a, &c) == -1,
              "a radius past CGL_PHYS2D_CAPSULE_MAX_R_Q4 is refused, not squared and wrapped");
        c = cap_px((CGL_PHYS2D_CAPSULE_LIMIT_Q4 >> 4) + 1, 0, 200, 100, 4);
        check(cgl_phys2d_capsule_add(&a, &c) == -1,
              "an endpoint past CGL_PHYS2D_CAPSULE_LIMIT_Q4 is refused too");
        check(cgl_phys2d_capsule_rejected() == (before + 3u), "and all three are counted");
        check(cgl_phys2d_capsule_count(&a) == 1u, "while the live count is untouched");

        for (j = 0; j < (int)CGL_PHYS2D_MAX_CAPSULES + 2; j++)
        {
            if (add_cap(&a, 120 + j, 40, 200 + j, 40, 3) >= 0)
            {
                added++;
            }
        }
        printf("     pool %d: added %d after the first, then the pool was full\n",
               (int)CGL_PHYS2D_MAX_CAPSULES, added);
        check(added == ((int)CGL_PHYS2D_MAX_CAPSULES - 1),
              "a full pool refuses the rest (and they are counted)");
        check(cgl_phys2d_capsule_count(&a) == (uint16_t)CGL_PHYS2D_MAX_CAPSULES,
              "and the live count is exactly the pool");

        check(cgl_phys2d_capsule_remove(&a, 3u), "slot 3 can be freed");
        check(cgl_phys2d_capsule_at(&a, 3u) == NULL, "and reads back as empty");
        check(cgl_phys2d_capsule_count(&a) == ((uint16_t)CGL_PHYS2D_MAX_CAPSULES - 1u),
              "with the count down by one");
        check(add_cap(&a, 120, 100, 200, 100, 8) == 3, "and the next add takes it back");
        {
            const uint32_t settled = cgl_phys2d_capsule_rejected();

            check(!cgl_phys2d_capsule_remove(&a, 99u),
                  "freeing a slot that does not exist is false, not a refusal");
            check(cgl_phys2d_capsule_rejected() == settled,
                  "so the refusal counter did not move for it either");
        }
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 2) A body stops exactly on the surface: no bounce, no drag ==\n");
    /* ----------------------------------------------------------------------- */
    {
        const cgl_phys2d_capsule_t *cap;
        int32_t ymin;
        int32_t ymax;

        /* A 80 px horizontal segment at y = 100 px, radius 8 px; a 6 px body dropped
           onto its middle from 20 px above at 8 px/step (the velocity ceiling). */
        cgl_phys2d_reset(&a);
        (void)add_cap(&a, 120, 100, 200, 100, 8);
        (void)cgl_phys2d_add(&a, CXX, (int16_t)(80 * CGL_PHYS2D_ONE), 0,
                             (int16_t)(8 * CGL_PHYS2D_ONE), RAD, 0u);
        cap = cgl_phys2d_capsule_at(&a, 0u);

        ymin = 1 << 20;
        ymax = -(1 << 20);
        for (i = 0; i < 40; i++)
        {
            cgl_phys2d_step(&a);
            if (a.body[0].y < ymin) { ymin = a.body[0].y; }
            if (a.body[0].y > ymax) { ymax = a.body[0].y; }
        }
        /* The expected rest is the segment's line (100 px) minus rsum (6 + 8 px). */
        printf("     rest at y = %d/16 px (expected %d), sweep %d..%d\n",
               (int)a.body[0].y, (int)((100 * CGL_PHYS2D_ONE) - (14 * CGL_PHYS2D_ONE)),
               (int)ymin, (int)ymax);
        check(a.body[0].y == (int16_t)((100 * CGL_PHYS2D_ONE) - (14 * CGL_PHYS2D_ONE)),
              "it comes to rest at exactly 100 px - (6 + 8) px = 86 px");
        check(a.body[0].vy == 0, "with the normal velocity exactly zero (inelastic, no restitution)");
        check(gap_q4(&a.body[0], cap) == 0, "and it sits exactly on the surface, not one unit inside");
        check(ymax <= (int16_t)((100 * CGL_PHYS2D_ONE) - (14 * CGL_PHYS2D_ONE)),
              "it never crossed the surface on the way in");

        /* Now the same approach with a tangential component: the wall must not slow
           it down. That is the no-friction guarantee, and it is an equality. */
        cgl_phys2d_reset(&a);
        (void)add_cap(&a, 120, 100, 200, 100, 8);
        (void)cgl_phys2d_add(&a, CXX, (int16_t)(80 * CGL_PHYS2D_ONE),
                             (int16_t)(3 * CGL_PHYS2D_ONE), (int16_t)(8 * CGL_PHYS2D_ONE), RAD, 0u);
        cgl_phys2d_step(&a);
        printf("     after the hit: v = (%d, %d)/16 px per step\n",
               (int)a.body[0].vx, (int)a.body[0].vy);
        check(a.body[0].vx == (int16_t)(3 * CGL_PHYS2D_ONE), "the tangential velocity is bit-identical");
        check(a.body[0].vy == 0, "and only the normal component was removed");

        /* And nothing jitters once it is resting: a body already on the surface with
           no velocity must stay put for a long time. This is what a normal that is
           not quite a unit vector, or a push that overshoots, would break. */
        {
            const int16_t rest_y = (int16_t)((100 * CGL_PHYS2D_ONE) - (14 * CGL_PHYS2D_ONE));

            for (i = 0; i < 200; i++)
            {
                cgl_phys2d_step(&a);
            }
            check(a.body[0].y == rest_y, "200 steps of resting on a wall do not creep by one unit");
        }
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 3) The three branches put the body in three different places ==\n");
    /* ----------------------------------------------------------------------- */
    {
        /* (a) near an end: the body is pushed along the segment's axis. A bare
           segment (r = 0) so only the 6 px body radius is in play. */
        cgl_phys2d_reset(&a);
        (void)add_cap(&a, 120, 100, 200, 100, 0);
        /* Approaching from the left and still short of P0. */
        (void)cgl_phys2d_add(&a, (int16_t)(100 * CGL_PHYS2D_ONE), CYY,
                             (int16_t)(8 * CGL_PHYS2D_ONE), 0, RAD, 0u);
        for (i = 0; i < 10; i++)
        {
            cgl_phys2d_step(&a);
        }
        printf("     left cap: x = %d px (expected %d), y = %d px\n",
               (int)(a.body[0].x >> 4), 120 - 6, (int)(a.body[0].y >> 4));
        check(a.body[0].x == (int16_t)((120 - 6) * CGL_PHYS2D_ONE),
              "a body short of P0 stops 6 px to its left (the end cap, not the line)");
        check(a.body[0].vx == 0, "and is stopped dead");

        /* (b) approaching from beyond P1: pushed along +x, and crucially **not** along
           the perpendicular. The projection here is past the end, so if the code had
           used the interior branch the body would be shoved in y instead, and it sits
           exactly on the line (y = 100) where that difference is unmistakable. */
        cgl_phys2d_reset(&a);
        (void)add_cap(&a, 120, 100, 200, 100, 0);
        (void)cgl_phys2d_add(&a, (int16_t)(204 * CGL_PHYS2D_ONE), CYY, 0, 0, RAD, 0u);
        cgl_phys2d_step(&a);
        printf("     right cap: x = %d px (expected %d), y = %d px (expected 100)\n",
               (int)(a.body[0].x >> 4), 200 + 6, (int)(a.body[0].y >> 4));
        check(a.body[0].x == (int16_t)((200 + 6) * CGL_PHYS2D_ONE),
              "a body past P1 is pushed out along the segment's axis, to 6 px right of P1");
        check(a.body[0].y == CYY, "and not one unit in y: the interior branch was not taken");

        /* (c) the middle: pushed along the perpendicular, and it lands **exactly** on
           the surface even though the normal is a rounded Q8 pair. The velocity is
           3,3 px/step -- exactly along a 45 degree segment -- so the normal speed is
           zero and the wall must not touch it at all. */
        cgl_phys2d_reset(&a);
        (void)add_cap(&a, 100, 100, 140, 140, 0);
        (void)cgl_phys2d_add(&a, (int16_t)(112 * CGL_PHYS2D_ONE), (int16_t)(108 * CGL_PHYS2D_ONE),
                             (int16_t)(3 * CGL_PHYS2D_ONE), (int16_t)(3 * CGL_PHYS2D_ONE), RAD, 0u);
        cgl_phys2d_step(&a);
        {
            const cgl_phys2d_capsule_t *cap = cgl_phys2d_capsule_at(&a, 0u);

            printf("     diagonal: gap after = %d/16 px, v = (%d, %d)/16\n",
                   (int)gap_q4(&a.body[0], cap), (int)a.body[0].vx, (int)a.body[0].vy);
            check(a.body[0].vx == (int16_t)(3 * CGL_PHYS2D_ONE),
                  "a body sliding exactly along the segment keeps its velocity unchanged");
            check(a.body[0].vy == (int16_t)(3 * CGL_PHYS2D_ONE), "on both axes");
            check((gap_q4(&a.body[0], cap) >= -1) && (gap_q4(&a.body[0], cap) <= 0),
                  "and it is placed on the perpendicular surface, within the Q8 rounding of the normal");
        }
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 4) A zero-length capsule is a kinematic circle, byte for byte ==\n");
    /* ----------------------------------------------------------------------- */
    {
        bool identical = true;

        /* World A: an immovable circle (a KINEMATIC body) about to be hit.
           World B: a capsule whose two ends are the same point, same radius.
           They are described differently and reach the body through different code
           paths, so "identical" here means the wall algebra and the circle solver
           really agree -- impulse for impulse, shift for shift. The moving body is
           `A.body[1]` in one world and `B.body[0]` in the other (a capsule is not a
           body and so occupies no pool slot), which is itself part of the claim. */
        cgl_phys2d_reset(&a);
        (void)cgl_phys2d_add(&a, (int16_t)(150 * CGL_PHYS2D_ONE), CYY, 0, 0,
                             (int16_t)(8 * CGL_PHYS2D_ONE), CGL_PHYS2D_FLAG_KINEMATIC);
        (void)cgl_phys2d_add(&a, (int16_t)(150 * CGL_PHYS2D_ONE), (int16_t)(80 * CGL_PHYS2D_ONE),
                             (int16_t)(2 * CGL_PHYS2D_ONE), (int16_t)(8 * CGL_PHYS2D_ONE), RAD, 0u);

        cgl_phys2d_reset(&b);
        (void)add_cap(&b, 150, 100, 150, 100, 8);
        (void)cgl_phys2d_add(&b, (int16_t)(150 * CGL_PHYS2D_ONE), (int16_t)(80 * CGL_PHYS2D_ONE),
                             (int16_t)(2 * CGL_PHYS2D_ONE), (int16_t)(8 * CGL_PHYS2D_ONE), RAD, 0u);

        check(a.count == 2u && b.count == 1u,
              "the kinematic circle takes a pool slot and the capsule does not");
        for (i = 0; i < 60; i++)
        {
            cgl_phys2d_step(&a);
            cgl_phys2d_step(&b);
            if (memcmp(&a.body[1], &b.body[0], sizeof(cgl_phys2d_body_t)) != 0)
            {
                identical = false;
                printf("     divergence at step %d: A=(%d,%d)v(%d,%d) B=(%d,%d)v(%d,%d)\n", i,
                       (int)a.body[1].x, (int)a.body[1].y, (int)a.body[1].vx, (int)a.body[1].vy,
                       (int)b.body[0].x, (int)b.body[0].y, (int)b.body[0].vx, (int)b.body[0].vy);
                break;
            }
        }
        check(identical,
              "60 steps against a KINEMATIC circle and against a P0==P1 capsule are byte-identical");
        check((a.body[0].x == (int16_t)(150 * CGL_PHYS2D_ONE)) &&
              (a.body[0].y == CYY) && (a.body[0].vx == 0) && (a.body[0].vy == 0),
              "and the immovable circle's centre and velocity never moved");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 5) A capsule no body can reach costs exactly nothing ==\n");
    /* ----------------------------------------------------------------------- */
    {
        bool identical = true;

        cgl_phys2d_reset(&a);
        cgl_phys2d_reset(&b);
        (void)cgl_phys2d_add(&a, (int16_t)(180 * CGL_PHYS2D_ONE), (int16_t)(100 * CGL_PHYS2D_ONE),
                             (int16_t)CGL_PHYS2D_ONE, 0, RAD, 0u);
        (void)cgl_phys2d_add(&a, (int16_t)(200 * CGL_PHYS2D_ONE), (int16_t)(150 * CGL_PHYS2D_ONE),
                             0, (int16_t)(-CGL_PHYS2D_ONE), 5, 0u);
        (void)cgl_phys2d_add(&a, (int16_t)(220 * CGL_PHYS2D_ONE), (int16_t)(110 * CGL_PHYS2D_ONE),
                             (int16_t)(-CGL_PHYS2D_ONE), (int16_t)CGL_PHYS2D_ONE, 4, 0u);
        (void)cgl_phys2d_add(&b, (int16_t)(180 * CGL_PHYS2D_ONE), (int16_t)(100 * CGL_PHYS2D_ONE),
                             (int16_t)CGL_PHYS2D_ONE, 0, RAD, 0u);
        (void)cgl_phys2d_add(&b, (int16_t)(200 * CGL_PHYS2D_ONE), (int16_t)(150 * CGL_PHYS2D_ONE),
                             0, (int16_t)(-CGL_PHYS2D_ONE), 5, 0u);
        (void)cgl_phys2d_add(&b, (int16_t)(220 * CGL_PHYS2D_ONE), (int16_t)(110 * CGL_PHYS2D_ONE),
                             (int16_t)(-CGL_PHYS2D_ONE), (int16_t)CGL_PHYS2D_ONE, 4, 0u);
        /* ... and a barrier in the far corner of the world, 140+ px from anywhere a
           body in this scene can get to in 100 steps (1 px/step each). */
        (void)add_cap(&b, -30, 200, -20, 210, 4);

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
        check(identical,
              "100 steps with an unreachable capsule are byte-identical to 100 steps without one");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 6) A kinematic body ploughs through a wall ==\n");
    /* ----------------------------------------------------------------------- */
    {
        cgl_phys2d_reset(&a);
        (void)add_cap(&a, 100, 100, 200, 100, 8);
        (void)cgl_phys2d_add(&a, (int16_t)(150 * CGL_PHYS2D_ONE), (int16_t)(60 * CGL_PHYS2D_ONE),
                             0, (int16_t)(8 * CGL_PHYS2D_ONE), RAD, CGL_PHYS2D_FLAG_KINEMATIC);
        for (i = 0; i < 12; i++)
        {
            cgl_phys2d_step(&a);
        }
        printf("     kinematic body crossed to y = %d px, v = (%d, %d)/16\n",
               (int)(a.body[0].y >> 4), (int)a.body[0].vx, (int)a.body[0].vy);
        check(a.body[0].y == (int16_t)((60 + (12 * 8)) * CGL_PHYS2D_ONE),
              "it passed straight through the wall, one full step per step");
        check(a.body[0].vy == (int16_t)(8 * CGL_PHYS2D_ONE), "with its velocity untouched");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 7) A closed box of four capsules holds every body, every step ==\n");
    /* ----------------------------------------------------------------------- */
    {
        /* Walls at x = 60 / 260 px, y = 40 / 160 px, 3 px thick, around 12 bodies of
           5 px. The invariants are checked after **every** step, because "fixed at
           the end" is exactly what a solver that resolves a pair twice would still
           pass while visibly twitching on screen. */
        const int wall_r = 3;
        const int body_r = 5;
        int32_t min_x = 1 << 20;
        int32_t max_x = -(1 << 20);
        int32_t min_y = 1 << 20;
        int32_t max_y = -(1 << 20);
        int escapes = 0;
        int penetrations = 0;

        cgl_phys2d_reset(&a);
        (void)add_cap(&a, 60, 40, 60, 160, wall_r);    /* left   */
        (void)add_cap(&a, 260, 40, 260, 160, wall_r);  /* right  */
        (void)add_cap(&a, 60, 40, 260, 40, wall_r);    /* top    */
        (void)add_cap(&a, 60, 160, 260, 160, wall_r);  /* bottom */
        check(cgl_phys2d_capsule_count(&a) == 4u, "four walls are live");

        for (i = 0; i < 12; i++)
        {
            const int col = i % 4;
            const int row = i / 4;

            (void)cgl_phys2d_add(&a, (int16_t)((95 + (col * 44)) * CGL_PHYS2D_ONE),
                                 (int16_t)((60 + (row * 40)) * CGL_PHYS2D_ONE),
                                 (int16_t)(((i % 7) - 3) * CGL_PHYS2D_ONE),
                                 (int16_t)(((i % 5) - 2) * CGL_PHYS2D_ONE),
                                 (int16_t)(body_r * CGL_PHYS2D_ONE), 0u);
        }

        for (i = 0; i < 600; i++)
        {
            uint16_t k;
            uint16_t c;

            cgl_phys2d_step(&a);
            for (k = 0u; k < a.count; k++)
            {
                const cgl_phys2d_body_t *bd = &a.body[k];

                if ((bd->flags & CGL_PHYS2D_FLAG_ACTIVE) == 0u)
                {
                    escapes++;
                    continue;
                }
                if (bd->x < min_x) { min_x = bd->x; }
                if (bd->x > max_x) { max_x = bd->x; }
                if (bd->y < min_y) { min_y = bd->y; }
                if (bd->y > max_y) { max_y = bd->y; }
                /* ... and nothing is inside a wall at the end of a step. The wall
                   pass runs last among the position solvers, so this must hold
                   exactly, and the tolerance is only the Q12.4 truncation of the
                   push itself. */
                for (c = 0u; c < 4u; c++)
                {
                    if (gap_q4(bd, cgl_phys2d_capsule_at(&a, c)) < -1)
                    {
                        penetrations++;
                    }
                }
            }
        }
        printf("     over 600 steps: centre box x %d..%d px, y %d..%d px\n",
               (int)(min_x >> 4), (int)(max_x >> 4), (int)(min_y >> 4), (int)(max_y >> 4));
        printf("     expected interior: x %d..%d px, y %d..%d px\n",
               60 + wall_r + body_r, 260 - wall_r - body_r, 40 + wall_r + body_r,
               160 - wall_r - body_r);
        check(escapes == 0, "no body was ever culled: the box really is closed");
        check(penetrations == 0, "and no body was inside a wall at the end of any of the 600 steps");
        check((min_x >= ((60 + wall_r + body_r) * CGL_PHYS2D_ONE) - 2) &&
              (max_x <= ((260 - wall_r - body_r) * CGL_PHYS2D_ONE) + 2),
              "every centre stayed inside the box in x");
        check((min_y >= ((40 + wall_r + body_r) * CGL_PHYS2D_ONE) - 2) &&
              (max_y <= ((160 - wall_r - body_r) * CGL_PHYS2D_ONE) + 2),
              "and in y");
    }

    /* ----------------------------------------------------------------------- */
    printf("\n== 8) Determinism, and reset really clears the barriers ==\n");
    /* ----------------------------------------------------------------------- */
    {
        bool identical = true;

        cgl_phys2d_reset(&a);
        cgl_phys2d_reset(&b);
        for (i = 0; i < 2; i++)
        {
            cgl_phys2d_t *w = (i == 0) ? &a : &b;

            (void)add_cap(w, 90, 120, 240, 60, 5);
            (void)cgl_phys2d_add(w, (int16_t)(160 * CGL_PHYS2D_ONE), (int16_t)(80 * CGL_PHYS2D_ONE),
                                 (int16_t)(2 * CGL_PHYS2D_ONE), (int16_t)(3 * CGL_PHYS2D_ONE), RAD, 0u);
        }
        for (i = 0; i < 200; i++)
        {
            cgl_phys2d_step(&a);
            cgl_phys2d_step(&b);
            if (!same(&a, &b))
            {
                identical = false;
                break;
            }
        }
        check(identical, "two identically-built worlds are byte-identical after 200 steps");

        cgl_phys2d_reset(&a);
        check(cgl_phys2d_capsule_count(&a) == 0u, "reset clears the barrier pool");
        check(cgl_phys2d_capsule_at(&a, 0u) == NULL, "and every slot reads back as free");
    }

    printf("\n%s (%d failing check(s))\n", (s_fails == 0) ? "PASS" : "FAIL", s_fails);
    return (s_fails == 0) ? 0 : 1;
}
