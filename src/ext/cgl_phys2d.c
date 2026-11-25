// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_phys2d.c
  * @brief   Minimal fixed point 2D circle physics world.
  ******************************************************************************
  */
#include <ext/cgl_phys2d.h>

/* Q8 unity: used for unit vectors and inverse masses. */
#define CGL_PHYS2D_Q8 256

/* -------------------------------------------------------------------------- */
/* helpers                                                                    */
/* -------------------------------------------------------------------------- */

static int16_t cgl_phys2d__clamp(int32_t v)
{
    if (v > CGL_PHYS2D_MAX_VELOCITY)
    {
        return (int16_t)CGL_PHYS2D_MAX_VELOCITY;
    }
    if (v < -CGL_PHYS2D_MAX_VELOCITY)
    {
        return (int16_t)(-CGL_PHYS2D_MAX_VELOCITY);
    }
    return (int16_t)v;
}

/* Integer square root (Newton), only called on actual overlaps. */
static int32_t cgl_phys2d__isqrt(int32_t n)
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

static inline bool cgl_phys2d__inside_world(const cgl_phys2d_body_t *b)
{
    return (b->x >= CGL_PHYS2D_WORLD_X0) && (b->x < (CGL_PHYS2D_WORLD_X0 + CGL_PHYS2D_WORLD_W)) &&
           (b->y >= CGL_PHYS2D_WORLD_Y0) && (b->y < (CGL_PHYS2D_WORLD_Y0 + CGL_PHYS2D_WORLD_H));
}

static inline int32_t cgl_phys2d__cell_index(int16_t x, int16_t y)
{
    int32_t cx = (int32_t)(x - CGL_PHYS2D_WORLD_X0) >> CGL_PHYS2D_CELL_SHIFT;
    int32_t cy = (int32_t)(y - CGL_PHYS2D_WORLD_Y0) >> CGL_PHYS2D_CELL_SHIFT;

    if (cx < 0)
    {
        cx = 0;
    }
    if (cx >= CGL_PHYS2D_GRID_W)
    {
        cx = CGL_PHYS2D_GRID_W - 1;
    }
    if (cy < 0)
    {
        cy = 0;
    }
    if (cy >= CGL_PHYS2D_GRID_H)
    {
        cy = CGL_PHYS2D_GRID_H - 1;
    }
    return (cy * CGL_PHYS2D_GRID_W) + cx;
}

/* -------------------------------------------------------------------------- */
/* narrow phase                                                               */
/* -------------------------------------------------------------------------- */

/**
 * Resolve one circle/circle contact.
 * `n` points from a to b; the impulse is purely inelastic (restitution 0).
 */
static void cgl_phys2d__resolve(cgl_phys2d_body_t *a, cgl_phys2d_body_t *b)
{
    int32_t dx = (int32_t)b->x - (int32_t)a->x;
    int32_t dy = (int32_t)b->y - (int32_t)a->y;
    int32_t rsum = (int32_t)a->r + (int32_t)b->r;
    int32_t d2 = (dx * dx) + (dy * dy);
    int32_t d;
    int32_t nx;
    int32_t ny;
    int32_t vn;
    int32_t inv_a;
    int32_t inv_b;
    int32_t inv_sum;
    int32_t j;
    int32_t overlap;

    if ((dx > 1024) || (dx < -1024) || (dy > 1024) || (dy < -1024))
    {
        return; /* only neighbours are ever offered by the broad phase */
    }
    if (d2 >= (rsum * rsum))
    {
        return;
    }

    inv_a = ((a->flags & CGL_PHYS2D_FLAG_KINEMATIC) != 0u) ? 0 : CGL_PHYS2D_Q8;
    inv_b = ((b->flags & CGL_PHYS2D_FLAG_KINEMATIC) != 0u) ? 0 : CGL_PHYS2D_Q8;
    inv_sum = inv_a + inv_b;

    d = cgl_phys2d__isqrt(d2);
    if (d == 0)
    {
        /* perfectly coincident: pick an arbitrary axis so they separate */
        dx = 1;
        dy = 0;
        d = 1;
    }
    nx = (dx * CGL_PHYS2D_Q8) / d;
    ny = (dy * CGL_PHYS2D_Q8) / d;

    if (inv_sum > 0)
    {
        vn = ((((int32_t)b->vx - (int32_t)a->vx) * nx) +
              (((int32_t)b->vy - (int32_t)a->vy) * ny)) >> 8;

        if (vn < 0)
        {
            j = (-vn * CGL_PHYS2D_Q8) / inv_sum;
            if (inv_a != 0)
            {
                a->vx = cgl_phys2d__clamp((int32_t)a->vx - (((j * inv_a) * nx) >> 16));
                a->vy = cgl_phys2d__clamp((int32_t)a->vy - (((j * inv_a) * ny) >> 16));
            }
            if (inv_b != 0)
            {
                b->vx = cgl_phys2d__clamp((int32_t)b->vx + (((j * inv_b) * nx) >> 16));
                b->vy = cgl_phys2d__clamp((int32_t)b->vy + (((j * inv_b) * ny) >> 16));
            }
        }
    }

    /* positional correction: push the two bodies fully apart, weighted by
       inverse mass (a kinematic body never moves) */
    overlap = rsum - d;
    if (overlap > 0)
    {
        if (inv_sum == 0)
        {
            return;
        }
        {
            int32_t push_a = (overlap * inv_a) / inv_sum;
            int32_t push_b = (overlap * inv_b) / inv_sum;
            a->x = (int16_t)((int32_t)a->x - ((push_a * nx) >> 8));
            a->y = (int16_t)((int32_t)a->y - ((push_a * ny) >> 8));
            b->x = (int16_t)((int32_t)b->x + ((push_b * nx) >> 8));
            b->y = (int16_t)((int32_t)b->y + ((push_b * ny) >> 8));
        }
    }
}

/* -------------------------------------------------------------------------- */
/* soft constraints                                                           */
/* -------------------------------------------------------------------------- */

/**
 * Refused constraint / capsule requests, and clamped time scales. All are
 * "the module said no" counters, in the sense the CytGL manual, appendix C, gives
 * them: a build that asks for nothing impossible keeps all three at 0.
 *
 * They are global (and read through a function) rather than per world, because a
 * refusal is not a property of any particular world -- and because a per-world
 * counter would have to live in `cgl_phys2d_t`, which is a published cost.
 */
static uint32_t s_spring_rejected;
static uint32_t s_time_clamped;
static uint32_t s_capsule_rejected;

uint32_t cgl_phys2d_spring_rejected(void)
{
    return s_spring_rejected;
}

uint32_t cgl_phys2d_time_clamped(void)
{
    return s_time_clamped;
}

uint32_t cgl_phys2d_capsule_rejected(void)
{
    return s_capsule_rejected;
}

#if CGL_PHYS2D_MAX_SPRINGS > 0
/**
 * Pull (or push) the pair along the unit normal `(nx, ny)` (Q8) by `mag` (Q12.4,
 * signed): `mag` is the amount the **relative** offset `b - a` shrinks by, split
 * between the two ends by inverse mass. Positive `mag` = the two bodies come
 * together, negative = they part.
 *
 * The second end's share is `drel - share_a` and not a second division of its own
 * inverse mass. That is the whole reason this is a function: two truncated divisions
 * need not add up to the total, so the relative motion would depend on the rounding
 * of the split -- which means the same spring would behave differently depending on
 * whether its far end happened to be an anchor or another body, and a rigid link
 * would drift by a unit every few steps. With the subtraction, the relative change is
 * *exactly* `mag` in both cases, and "the stiffness is a statement about the
 * constraint" (see the stability bound above) is true rather than approximately true.
 * It also costs one division instead of two.
 *
 * `as_velocity` picks the field pair: velocities for a force or a damping impulse
 * (applied before the integration), positions for a rigid link (solved after it).
 * Velocities go through `cgl_phys2d__clamp()`; positions are assigned directly, since
 * the world is -40..360 px and nowhere near the int16 bound.
 */
static void cgl_phys2d__spring_apply(cgl_phys2d_body_t *a, cgl_phys2d_body_t *b,
                                     int32_t mag, int32_t nx, int32_t ny,
                                     int32_t inv_a, int32_t inv_b, int32_t inv_sum,
                                     bool as_velocity)
{
    /* The relative change: positive `mag` has to *shrink* `b - a`, so the change
       points the other way along the normal. */
    int32_t drel_x = -((mag * nx) >> 8);
    int32_t drel_y = -((mag * ny) >> 8);
    int32_t sa_x = (drel_x * inv_a) / inv_sum;
    int32_t sa_y = (drel_y * inv_a) / inv_sum;

    if (inv_a != 0)
    {
        /* `a` moves *against* the relative change: the offset `b - a` grows when `b`
           goes forward and `a` goes back. */
        if (as_velocity)
        {
            a->vx = cgl_phys2d__clamp((int32_t)a->vx - sa_x);
            a->vy = cgl_phys2d__clamp((int32_t)a->vy - sa_y);
        }
        else
        {
            a->x = (int16_t)((int32_t)a->x - sa_x);
            a->y = (int16_t)((int32_t)a->y - sa_y);
        }
    }
    if (inv_b != 0)
    {
        int32_t sb_x = drel_x - sa_x;
        int32_t sb_y = drel_y - sa_y;

        if (as_velocity)
        {
            b->vx = cgl_phys2d__clamp((int32_t)b->vx + sb_x);
            b->vy = cgl_phys2d__clamp((int32_t)b->vy + sb_y);
        }
        else
        {
            b->x = (int16_t)((int32_t)b->x + sb_x);
            b->y = (int16_t)((int32_t)b->y + sb_y);
        }
    }
}

/**
 * One constraint pass.
 *
 * `rigid == false` runs **before** the integration and edits velocities (the spring
 * is an acceleration, and the step's integrator then moves the bodies by the
 * velocity it produced -- the same semi-implicit order as everything else in this
 * file). `rigid == true` runs **after** the contact solve and edits positions,
 * because a positional projection has to see the final positions of the step; it
 * therefore wins over a contact *for that step*, and a third body pressing on one
 * end can push it off the rest length again on the next one. One relaxation pass,
 * deliberately: the alternative (iterate until convergence) needs a tolerance, a
 * loop bound and a story about non-convergence, for a module whose whole budget is
 * a few hundred microseconds per step.
 *
 * Where "the spring explodes" comes from
 * --------------------------------------
 * A soft spring is an explicit force integrated by the same symplectic Euler step
 * as everything else, so its stability is a fact about that integrator: with `s`
 * the stretch and `v` the relative normal speed, `v += k*s` then `s += v` gives
 * `s(n+2) + (k - 2)*s(n+1) + s(n) = 0`, whose roots have modulus 1 exactly while
 * `0 <= k <= 4`. In the field's units (`k = k_q8 / 256`) that is
 *
 *     k_q8 <= 1024      (4.0)
 *
 * and it is the same bound for an anchor as for two dynamic bodies precisely
 * because the split above is by inverse mass: the constraint's stiffness, not the
 * pair's reduced mass, is what `k_q8` names. Past the bound the pair oscillates
 * with growing amplitude until `cgl_phys2d__clamp()` catches it per component --
 * which does **not** save it, it just turns a blow-up into a body pinned at 8 px
 * per step. Above about 1024 the honest answer is `CGL_PHYS2D_SPRING_RIGID`: an
 * inextensible link is a positional problem, not a stiff force.
 *
 * Three decisions in the prologue both passes share (the vector between the two
 * bodies, the distance, the Q8 normal):
 *
 *   - **`d2 == 0` is skipped, not given an arbitrary axis.** The contact solver
 *     does pick (1,0) for coincident circles, because two overlapping bodies *must*
 *     be separated. A spring at zero length has no direction to pull along, and
 *     inventing one would make the first frames of a well-formed scene depend on a
 *     tie-break. A constraint is allowed to be undefined; a contact is not.
 *   - **`err == 0` touches nothing at all**, which is what lets the test suite
 *     assert that a satisfied rigid constraint is byte-for-byte a no-op.
 *   - **the split is by inverse mass, not by mass ratio**, and that is why the
 *     bound above is one number: "the relative motion changes by exactly F" holds
 *     whether the far end is an anchor or another body.
 */
static void cgl_phys2d__springs(cgl_phys2d_t *w, bool rigid)
{
    uint16_t si;

    for (si = 0u; si < w->spring_count; si++)
    {
        const cgl_phys2d_spring_t *sp = &w->spring[si];
        cgl_phys2d_body_t *a;
        cgl_phys2d_body_t *b;
        int32_t inv_a;
        int32_t inv_b;
        int32_t inv_sum;
        int32_t dx;
        int32_t dy;
        int32_t d2;
        int32_t d;
        int32_t nx;
        int32_t ny;

        if (sp->a < 0)
        {
            continue; /* free slot */
        }
        if (((sp->flags & CGL_PHYS2D_SPRING_RIGID) != 0u) != rigid)
        {
            continue; /* the other pass owns it */
        }
        /* A spring is only as alive as its endpoints: a body culled at the domain
           edge cannot be pulled by anything, and pretending otherwise would drag
           the other end towards a body that is no longer in the world. */
        a = &w->body[sp->a];
        b = &w->body[sp->b];
        if (((a->flags & CGL_PHYS2D_FLAG_ACTIVE) == 0u) ||
            ((b->flags & CGL_PHYS2D_FLAG_ACTIVE) == 0u))
        {
            continue;
        }

        dx = (int32_t)b->x - (int32_t)a->x;
        dy = (int32_t)b->y - (int32_t)a->y;
        d2 = (dx * dx) + (dy * dy);
        if (d2 == 0)
        {
            continue; /* coincident: no direction (see the note above) */
        }
        d = cgl_phys2d__isqrt(d2);
        if (d == 0)
        {
            continue; /* unreachable for d2 != 0, but isqrt is not total */
        }
        nx = (dx * CGL_PHYS2D_Q8) / d;
        ny = (dy * CGL_PHYS2D_Q8) / d;

        inv_a = ((a->flags & CGL_PHYS2D_FLAG_KINEMATIC) != 0u) ? 0 : CGL_PHYS2D_Q8;
        inv_b = ((b->flags & CGL_PHYS2D_FLAG_KINEMATIC) != 0u) ? 0 : CGL_PHYS2D_Q8;
        inv_sum = inv_a + inv_b;
        if (inv_sum == 0)
        {
            continue; /* two anchors: nothing to move, nothing to solve */
        }

        if (rigid)
        {
            int32_t err = d - (int32_t)sp->rest;
            int32_t rvn;

            /* An inextensible link is **two** statements, not one: the length is the
               rest length, *and* the relative speed along the link is zero. Solving
               only the first is the mistake that makes a "rigid link" behave like a
               rail with no rails: a body given a sideways velocity is carried
               outwards by the position projection, its velocity ends up radial, and
               it simply parks itself at the end of its arm. Removing the axial
               relative velocity -- the same share-of-the-relative-change arithmetic
               as the contact solver's inelastic impulse, along the link instead of
               along a contact normal -- is what turns a link into a pendulum. */
            if (err != 0)
            {
                cgl_phys2d__spring_apply(a, b, err, nx, ny, inv_a, inv_b, inv_sum, false);
            }
            rvn = ((((int32_t)b->vx - (int32_t)a->vx) * nx) +
                   (((int32_t)b->vy - (int32_t)a->vy) * ny)) >> 8;
            if (rvn != 0)
            {
                cgl_phys2d__spring_apply(a, b, rvn, nx, ny, inv_a, inv_b, inv_sum, true);
            }
        }
        else
        {
            /* force: `stretch` positive means "too long, pull them together". */
            if (sp->k_q8 != 0u)
            {
                int32_t stretch = d - (int32_t)sp->rest;

                if (stretch != 0)
                {
                    int32_t f = ((int32_t)sp->k_q8 * stretch) >> 8; /* Q12.4, relative */

                    cgl_phys2d__spring_apply(a, b, f, nx, ny, inv_a, inv_b, inv_sum, true);
                }
            }

            /* damping: remove `damp_q8/256` of the **relative normal** speed. Same
               split, so the damping is a property of the constraint rather than of
               which end happens to be kinematic -- the trap the helper exists to
               close. */
            if (sp->damp_q8 != 0u)
            {
                int32_t rvn = ((((int32_t)b->vx - (int32_t)a->vx) * nx) +
                               (((int32_t)b->vy - (int32_t)a->vy) * ny)) >> 8;
                int32_t imp = (rvn * (int32_t)sp->damp_q8) >> 8; /* Q12.4, relative */

                if (imp != 0)
                {
                    cgl_phys2d__spring_apply(a, b, imp, nx, ny, inv_a, inv_b, inv_sum, true);
                }
            }
        }
    }
}
#endif /* CGL_PHYS2D_MAX_SPRINGS > 0 */

/* -------------------------------------------------------------------------- */
/* broad phase                                                                */
/* -------------------------------------------------------------------------- */

static void cgl_phys2d__integrate(cgl_phys2d_t *w)
{
    uint16_t i;

    for (i = 0u; i < w->count; i++)
    {
        cgl_phys2d_body_t *b = &w->body[i];

        if ((b->flags & CGL_PHYS2D_FLAG_ACTIVE) == 0u)
        {
            continue;
        }
        b->x = (int16_t)((int32_t)b->x + b->vx);
        b->y = (int16_t)((int32_t)b->y + b->vy);

        /* vertical axis (2.5D): ballistic + floor. Never touches the solver. */
        b->vz = (int16_t)((int32_t)b->vz - CGL_PHYS2D_GRAVITY_Z_Q4);
        b->z = (int16_t)((int32_t)b->z + b->vz);
        if (b->z <= 0)
        {
            b->z = 0;
            if (b->vz < -(int32_t)CGL_PHYS2D_LAND_MIN_Q4)
            {
                b->vz = (int16_t)(-(((int32_t)b->vz * (int32_t)CGL_PHYS2D_LAND_REST_Q8) >> 8));
            }
            else
            {
                b->vz = 0; /* soft landing: sit perfectly still, no sub-pixel buzz */
            }
        }
    }
}

/**
 * Turn plane speed into a vertical hop.
 *
 * Runs *after* the contact solve, so it sees the post-impact velocities: a dot
 * the ball just hit is fast, and fast dots take off, arc and skip - which is
 * the whole point of the 2.5D axis. Kinematic bodies (the balls) are excluded:
 * they plough along the floor instead of leaping.
 *
 * Because there is no friction in this world, a body that keeps sliding keeps
 * hopping. That is deliberate: it reads as debris skipping across the floor,
 * and the domain cull removes it soon after anyway.
 */
static void cgl_phys2d__launch(cgl_phys2d_t *w)
{
    uint16_t i;

    for (i = 0u; i < w->count; i++)
    {
        cgl_phys2d_body_t *b = &w->body[i];
        int32_t ax;
        int32_t ay;
        int32_t speed;
        int32_t vz;

        if ((b->flags & (CGL_PHYS2D_FLAG_ACTIVE | CGL_PHYS2D_FLAG_KINEMATIC)) !=
            CGL_PHYS2D_FLAG_ACTIVE)
        {
            continue; /* inactive, or a kinematic ball */
        }
        /*
         * "On the floor right now" is the whole test. It must NOT also require
         * vz <= 0: the landing restitution above deliberately leaves a resting
         * body with a small positive vz (it is what keeps it from buzzing at
         * sub-pixel heights), and requiring vz <= 0 would therefore block the
         * launch forever. Overwriting that residual vz with the launch speed is
         * exactly what should happen.
         */
        if (b->z != 0)
        {
            continue; /* airborne */
        }

        ax = (b->vx < 0) ? -(int32_t)b->vx : (int32_t)b->vx;
        ay = (b->vy < 0) ? -(int32_t)b->vy : (int32_t)b->vy;
        speed = (ax > ay) ? ax : ay;
        if (speed <= (int32_t)CGL_PHYS2D_LAUNCH_MIN_Q4)
        {
            continue;
        }

        vz = ((speed - (int32_t)CGL_PHYS2D_LAUNCH_MIN_Q4) *
              (int32_t)CGL_PHYS2D_LAUNCH_GAIN_Q8) >> 8;
        if (vz > (int32_t)CGL_PHYS2D_MAX_VZ)
        {
            vz = (int32_t)CGL_PHYS2D_MAX_VZ;
        }
        b->vz = (int16_t)vz;
    }
}

static void cgl_phys2d__build_grid(cgl_phys2d_t *w)
{
    uint16_t i;
    int32_t c;

    for (c = 0; c < CGL_PHYS2D_GRID_CELLS; c++)
    {
        w->cell_head[c] = -1;
    }

    w->active = 0u;
    w->active_dynamic = 0u;
    for (i = 0u; i < w->count; i++)
    {
        cgl_phys2d_body_t *b = &w->body[i];

        if ((b->flags & CGL_PHYS2D_FLAG_ACTIVE) == 0u)
        {
            continue;
        }
        if (!cgl_phys2d__inside_world(b))
        {
            if ((b->flags & CGL_PHYS2D_FLAG_KINEMATIC) == 0u)
            {
                b->flags &= (uint16_t)~CGL_PHYS2D_FLAG_ACTIVE;
                b->vx = 0;
                b->vy = 0;
                continue;
            }
            /* kinematic bodies keep running so they can re-enter the world */
            continue;
        }
        c = cgl_phys2d__cell_index(b->x, b->y);
        w->next[i] = w->cell_head[c];
        w->cell_head[c] = (int16_t)i;
        w->active++;
        if ((b->flags & CGL_PHYS2D_FLAG_KINEMATIC) == 0u)
        {
            w->active_dynamic++;
        }
    }
}

/**
 * Forward neighbour offsets.
 *
 * Scanning only the "forward" half of the 3x3 neighbourhood (plus the cell
 * itself) visits every unordered pair of cells exactly once, which halves the
 * inner work compared to scanning all nine cells and rejecting duplicates.
 */
static const int8_t cgl_phys2d__offsets[5][2] = {
    {0, 0}, {1, -1}, {1, 0}, {1, 1}, {0, 1}
};

static void cgl_phys2d__solve_grid(cgl_phys2d_t *w)
{
    int32_t cy;

    for (cy = 0; cy < CGL_PHYS2D_GRID_H; cy++)
    {
        int32_t cx;
        for (cx = 0; cx < CGL_PHYS2D_GRID_W; cx++)
        {
            int32_t c = (cy * CGL_PHYS2D_GRID_W) + cx;
            int16_t ia;

            for (ia = w->cell_head[c]; ia >= 0; ia = w->next[ia])
            {
                const cgl_phys2d_body_t *a = &w->body[ia];
                /* Hoist the fields of `a`: the compiler cannot prove that
                   resolve() does not alias them, so it would reload all three
                   for every neighbour otherwise. */
                int32_t ax = a->x;
                int32_t ay = a->y;
                int32_t ar = a->r;
                uint8_t k;

                for (k = 0u; k < 5u; k++)
                {
                    int32_t nx = cx + cgl_phys2d__offsets[k][0];
                    int32_t ny = cy + cgl_phys2d__offsets[k][1];
                    int32_t nc;
                    int16_t ib;

                    if ((nx < 0) || (nx >= CGL_PHYS2D_GRID_W) || (ny < 0) || (ny >= CGL_PHYS2D_GRID_H))
                    {
                        continue;
                    }
                    nc = (ny * CGL_PHYS2D_GRID_W) + nx;

                    for (ib = w->cell_head[nc]; ib >= 0; ib = w->next[ib])
                    {
                        const cgl_phys2d_body_t *b = &w->body[ib];
                        int32_t dx;
                        int32_t dy;
                        int32_t rsum;

                        if ((k == 0u) && (ib <= ia))
                        {
                            continue; /* same cell: only handle ib > ia once */
                        }

                        /* Cheap inline reject: most neighbour pairs never touch,
                           so resolve() is only entered for real contacts. */
                        dx = (int32_t)b->x - ax;
                        dy = (int32_t)b->y - ay;
                        rsum = ar + (int32_t)b->r;
                        if (((dx * dx) + (dy * dy)) < (rsum * rsum))
                        {
                            cgl_phys2d__resolve(&w->body[ia], &w->body[ib]);
                            /* resolve() may have moved a, refresh the cache */
                            ax = w->body[ia].x;
                            ay = w->body[ia].y;
                        }
                    }
                }
            }
        }
    }
}

/* -------------------------------------------------------------------------- */
/* barriers (static capsules)                                                 */
/* -------------------------------------------------------------------------- */

#if CGL_PHYS2D_MAX_CAPSULES > 0
/**
 * Resolve one contact between `b` and an **infinitely heavy** surface: unit normal
 * `(nx, ny)` (Q8, pointing from the surface towards the body) and penetration
 * `overlap` (Q12.4, > 0).
 *
 * It is `cgl_phys2d__resolve()` with the second body replaced by the two facts that
 * make a surface kinematic -- its inverse mass is 0 and its velocity is 0 -- so the
 * split collapses and only the body moves. Reading it as "the contact solver
 * against a wall" is the point: the inelastic impulse removes the body's speed
 * *along* the normal and leaves the tangential component completely alone, because
 * this world has no friction at all (module header). A dot sliding along a wall
 * therefore keeps sliding at exactly the speed it arrived with.
 *
 * `overlap` is applied in full, and it is the same argument as the contact
 * solver's: the surface cannot move, so the whole correction is the body's. Because
 * `|n|` is 256 (a unit vector in Q8) and the shift truncates, the push can never
 * overshoot the surface -- which is what makes a second pass over the same pair a
 * no-op rather than a bounce.
 *
 * The impulse is written in `cgl_phys2d__resolve()`'s impulse form -- `j = -vn`
 * and `inv_sum == 256`, its two kinematic-body substitutions -- rather than as the
 * algebraically equal `v -= (vn * n) >> 8`. The two differ by one Q12.4 unit
 * whenever `vn * n` is not a multiple of 256, because an arithmetic shift rounds
 * towards minus infinity, and the difference of one unit is *not* harmless here:
 * it accumulates, over steps, into visibly different trajectories. Keeping the
 * exact expression is what makes "a wall is a kinematic circle" a numerical fact
 * the test suite can pin byte for byte instead of an analogy.
 */
static void cgl_phys2d__contact_fixed(cgl_phys2d_body_t *b, int32_t nx, int32_t ny,
                                      int32_t overlap)
{
    int32_t vn = (((int32_t)b->vx * nx) + ((int32_t)b->vy * ny)) >> 8;

    if (vn < 0)
    {
        const int32_t j = -vn; /* `(-vn * Q8) / inv_sum` with inv_sum == Q8 */

        b->vx = cgl_phys2d__clamp((int32_t)b->vx + (((j * CGL_PHYS2D_Q8) * nx) >> 16));
        b->vy = cgl_phys2d__clamp((int32_t)b->vy + (((j * CGL_PHYS2D_Q8) * ny) >> 16));
    }
    b->x = (int16_t)((int32_t)b->x + ((overlap * nx) >> 8));
    b->y = (int16_t)((int32_t)b->y + ((overlap * ny) >> 8));
}

/**
 * Circle vs capsule, one body, one shape.
 *
 * The closest point of a segment to a point is one of exactly three things, and
 * which one it is decides the contact normal:
 *
 *   - the projection of the body onto the segment falls **before P0** (`dot <= 0`),
 *     so the closest feature is the end cap -- a *circle* centred on P0;
 *   - it falls **after P1** (`dot >= len2`) -- a circle centred on P1;
 *   - otherwise it is **interior**, and the closest point is the perpendicular
 *     foot, so the normal is the segment's own perpendicular and the distance is
 *     the body's lateral offset from the line.
 *
 * Only the third case needs the projection at all, and it is worth noticing what it
 * does **not** need: the foot's *position*. The contact needs the distance and the
 * direction, nothing else, so no code here ever forms `p0 + t*(p1-p0)`. That is not
 * a micro-optimisation. In Q12.4 the fraction `t` costs `dot * 256` in an `int32_t`,
 * which overflows for any segment longer than about 180 px -- i.e. for every
 * full-width wall. Deriving the normal from the cross product instead side-steps the
 * overflow entirely and is exact, because for an interior contact the normal *is*
 * the perpendicular: no division of a vector by a length, and no rounding of a
 * projected point, is involved in the geometry at all.
 *
 * A zero-length segment (`len2 == 0`) is not a degenerate case to reject: it is a
 * circle, which is exactly what a caller who passed `P1 == P0` asked for. It falls
 * into the end-cap path with both ends the same, so it needs no code of its own
 * beyond never dividing by `len`.
 */
static void cgl_phys2d__capsule_hit(cgl_phys2d_body_t *b, const cgl_phys2d_capsule_t *cap)
{
    const int32_t dx = (int32_t)cap->x1 - (int32_t)cap->x0;
    const int32_t dy = (int32_t)cap->y1 - (int32_t)cap->y0;
    const int32_t len2 = (dx * dx) + (dy * dy);
    const int32_t rsum = (int32_t)b->r + (int32_t)cap->r;
    int32_t ax;
    int32_t ay;
    int32_t d;
    int32_t d2;
    int32_t nx;
    int32_t ny;

    if (len2 == 0)
    {
        ax = (int32_t)b->x - (int32_t)cap->x0;
        ay = (int32_t)b->y - (int32_t)cap->y0;
    }
    else
    {
        const int32_t px = (int32_t)b->x - (int32_t)cap->x0;
        const int32_t py = (int32_t)b->y - (int32_t)cap->y0;
        const int32_t dot = (px * dx) + (py * dy);

        if (dot <= 0)
        {
            ax = px;
            ay = py;
        }
        else if (dot >= len2)
        {
            ax = (int32_t)b->x - (int32_t)cap->x1;
            ay = (int32_t)b->y - (int32_t)cap->y1;
        }
        else
        {
            /* interior. `cross` (= the 2D cross product of the segment and the vector
               to the body) is the signed lateral offset scaled by |segment|, so the
               distance is `|cross| / len` and its sign says which side of the line
               the body is on. Both are inside int32 given the bounds
               `cgl_phys2d_capsule_add()` enforces and the int16 body coordinates. */
            const int32_t cross = (dx * py) - (dy * px);
            const int32_t len = cgl_phys2d__isqrt(len2);
            int32_t dist;

            if (len == 0)
            {
                return; /* unreachable for len2 != 0, but isqrt is not total */
            }
            dist = (cross < 0) ? ((-cross) / len) : (cross / len);
            if (dist >= rsum)
            {
                return;
            }
            /* Unit perpendicular pointing from the line towards the body: rotating
               `(dx, dy)` by +90 degrees gives `(-dy, dx)`, and `cross` is exactly the
               sign of the body's side, so it also picks the correct sense. */
            if (cross >= 0)
            {
                nx = ((-dy) * CGL_PHYS2D_Q8) / len;
                ny = (dx * CGL_PHYS2D_Q8) / len;
            }
            else
            {
                nx = (dy * CGL_PHYS2D_Q8) / len;
                ny = ((-dx) * CGL_PHYS2D_Q8) / len;
            }
            cgl_phys2d__contact_fixed(b, nx, ny, rsum - dist);
            return;
        }
    }

    /* The two end caps, and the whole zero-length segment: a plain circle contact. */
    d2 = (ax * ax) + (ay * ay);
    if (d2 >= (rsum * rsum))
    {
        return;
    }
    d = cgl_phys2d__isqrt(d2);
    if (d == 0)
    {
        /* The body's centre is exactly on the cap. Something *must* push it off, so
           an arbitrary axis is right here -- the same call the contact solver makes
           for two coincident circles, and for the same reason. (A spring, which is
           allowed to be undefined, skips this case instead; a contact is not.) */
        nx = CGL_PHYS2D_Q8;
        ny = 0;
    }
    else
    {
        nx = (ax * CGL_PHYS2D_Q8) / d;
        ny = (ay * CGL_PHYS2D_Q8) / d;
    }
    cgl_phys2d__contact_fixed(b, nx, ny, rsum - d);
}

/**
 * The barrier pass: every live capsule against every active dynamic body.
 *
 * The AABB reject **is** the broad phase, and it is exact in the sense that
 * matters: the capsule's bounding box grown by the body's radius contains the
 * capsule, so the reject can only skip a pair that cannot touch and a missed
 * contact is impossible for the shapes this module has. The cost is `count` cheap
 * compares per capsule, with no cell arithmetic and no dedup -- see the note above
 * `cgl_phys2d_capsule_t` for why leaving the grid is the right trade here.
 *
 * Kinematic bodies are skipped rather than resolved-and-ignored. The push is
 * weighted by inverse mass and theirs is 0, so `cgl_phys2d__contact_fixed()` would
 * do nothing to them anyway; skipping says *why* in one line -- "the wrecking ball
 * ploughs through walls, because it is the thing that does the ploughing" -- and it
 * keeps the two heaviest bodies out of the inner loop.
 */
static void cgl_phys2d__capsules(cgl_phys2d_t *w)
{
    uint16_t ci;

    for (ci = 0u; ci < (uint16_t)CGL_PHYS2D_MAX_CAPSULES; ci++)
    {
        const cgl_phys2d_capsule_t *cap = &w->capsule[ci];
        int32_t lo_x;
        int32_t hi_x;
        int32_t lo_y;
        int32_t hi_y;
        uint16_t i;

        if (cap->r < 0)
        {
            continue; /* free slot */
        }
        lo_x = ((cap->x0 < cap->x1) ? (int32_t)cap->x0 : (int32_t)cap->x1) - (int32_t)cap->r;
        hi_x = ((cap->x0 > cap->x1) ? (int32_t)cap->x0 : (int32_t)cap->x1) + (int32_t)cap->r;
        lo_y = ((cap->y0 < cap->y1) ? (int32_t)cap->y0 : (int32_t)cap->y1) - (int32_t)cap->r;
        hi_y = ((cap->y0 > cap->y1) ? (int32_t)cap->y0 : (int32_t)cap->y1) + (int32_t)cap->r;

        for (i = 0u; i < w->count; i++)
        {
            cgl_phys2d_body_t *b = &w->body[i];

            if ((b->flags & CGL_PHYS2D_FLAG_ACTIVE) == 0u)
            {
                continue; /* culled at the domain edge */
            }
            if ((b->flags & CGL_PHYS2D_FLAG_KINEMATIC) != 0u)
            {
                continue; /* infinite mass: a wall cannot push the wrecking ball */
            }
            if ((((int32_t)b->x + b->r) < lo_x) || (((int32_t)b->x - b->r) > hi_x) ||
                (((int32_t)b->y + b->r) < lo_y) || (((int32_t)b->y - b->r) > hi_y))
            {
                continue;
            }
            cgl_phys2d__capsule_hit(b, cap);
        }
    }
}
#endif /* CGL_PHYS2D_MAX_CAPSULES > 0 */

/* -------------------------------------------------------------------------- */
/* public API                                                                 */
/* -------------------------------------------------------------------------- */

/**
 * Empty the world, keeping the storage.
 *
 * Two things here are more than zeroing, and both are about what a **reset world
 * must mean**:
 *
 *   - the time **scale is set back to real time**, not left alone. A world has no
 *     separate init call, so this is the only function that can establish its
 *     invariants -- and `0` already means "frozen", so leaving the field alone
 *     would make a static (zero-initialised) world that is reset and then advanced
 *     sit perfectly still, with nothing in the code saying why. "A world that was
 *     just reset runs at real time" is a fact a caller can rely on; a caller that
 *     wants a frozen world sets the scale after the reset, which is also the moment
 *     it knows the bodies it is about to freeze.
 *   - the time **accumulator is zeroed**: a remainder carried across a rebuild
 *     would make the rebuilt world's very first frame come out a fraction of a step
 *     early. Same reasoning as the bullet time page's own restart (which is where
 *     this rule was learned), just for the world's own clock.
 *
 * The two optional pools go the same way -- every slot marked free, every count
 * back to 0 -- and that is more than tidiness: a barrier left behind by a previous
 * scene would silently reshape the next one, and "the wall is still there after the
 * level reloaded" is not a bug a zero-initialised world can have.
 */
void cgl_phys2d_reset(cgl_phys2d_t *w)
{
    w->count = 0u;
    w->active = 0u;
    w->active_dynamic = 0u;
    w->step = 0u;
#if CGL_PHYS2D_MAX_SPRINGS > 0
    {
        uint16_t si;

        for (si = 0u; si < (uint16_t)CGL_PHYS2D_MAX_SPRINGS; si++)
        {
            w->spring[si].a = -1; /* free: nothing else marks a slot as unused */
        }
        w->spring_count = 0u;
    }
#endif
#if CGL_PHYS2D_MAX_CAPSULES > 0
    {
        uint16_t ci;

        for (ci = 0u; ci < (uint16_t)CGL_PHYS2D_MAX_CAPSULES; ci++)
        {
            w->capsule[ci].r = -1; /* free: nothing else marks a slot as unused */
        }
        w->capsule_count = 0u;
    }
#endif
    w->time_scale = (uint16_t)CGL_PHYS2D_TIME_ONE;
    w->time_accum = 0u;
}

#if CGL_PHYS2D_USER_STORAGE
bool cgl_phys2d_init_storage(cgl_phys2d_t *w, const cgl_phys2d_storage_t *st)
{
    if ((w == NULL) || (st == NULL))
    {
        return false;
    }
    /* Clear the world first: if the storage is rejected, the world must be inert
       rather than holding stale pointers into somebody else's memory. */
    w->body = NULL;
    w->next = NULL;
    w->cell_head = NULL;
    w->capacity = 0u;
    cgl_phys2d_reset(w);

    /* The bound is the index type, not the counter type: see the `_Static_assert`
       in cgl_phys2d.h. `capacity` is a uint16_t, so > 32767 is the only thing left to
       reject here. */
    if ((st->body == NULL) || (st->next == NULL) || (st->cell_head == NULL) ||
        (st->capacity == 0u) || (st->capacity > 32767u))
    {
        return false;
    }

    w->body = st->body;
    w->next = st->next;
    w->cell_head = st->cell_head;
    w->capacity = st->capacity;
    /* An empty world has no active bodies and no valid chain, but every array is
       reachable, so a `cgl_phys2d_add()` on it behaves exactly like the embedded form
       (the grid is rebuilt at the start of every step anyway). */
    return true;
}
#endif

int cgl_phys2d_add(cgl_phys2d_t *w, int16_t x, int16_t y, int16_t vx, int16_t vy,
               int16_t r, uint16_t flags)
{
    cgl_phys2d_body_t *b;

    if (w->count >= cgl_phys2d_capacity(w))
    {
        return -1;
    }
    b = &w->body[w->count];
    b->x = x;
    b->y = y;
    b->vx = vx;
    b->vy = vy;
    b->r = r;
    b->z = 0;
    b->vz = 0;
    b->flags = (uint16_t)(flags | CGL_PHYS2D_FLAG_ACTIVE);
    w->count++;
    return (int)w->count - 1;
}

void cgl_phys2d_step(cgl_phys2d_t *w)
{
#if CGL_PHYS2D_USER_STORAGE
    /* A world whose `cgl_phys2d_init_storage()` was rejected -- or which was never
       bound at all -- has no storage to simulate, so it is inert rather than a
       null dereference. (The embedded form has nothing to check: the storage is
       the struct.) */
    if ((w->body == NULL) || (w->cell_head == NULL))
    {
        return;
    }
#endif
#if CGL_PHYS2D_MAX_SPRINGS > 0
    /* The two calls are inside the `#if` rather than being no-ops in a function, so
       that a world without constraints compiles to **exactly** the code it did
       before this feature existed -- the same "unused costs 0 bytes" rule the body
       pool's `_Static_assert` block and the `.o`-level symbol check in the manual,
       appendix E, are about. */
    cgl_phys2d__springs(w, false); /* forces, before the integrator reads the velocity */
#endif
    cgl_phys2d__integrate(w);
    cgl_phys2d__build_grid(w);
    cgl_phys2d__solve_grid(w);
#if CGL_PHYS2D_MAX_SPRINGS > 0
    cgl_phys2d__springs(w, true); /* links, after the solve: the positions are final */
#endif
#if CGL_PHYS2D_MAX_CAPSULES > 0
    /* Barriers last among the position solvers. A body visibly *inside* a wall is
       the artefact a viewer notices, so the wall gets the final say; the cost is the
       documented one-relaxation-pass trade-off -- a rigid link shoved by a wall is
       stretched until the next step. (Neither pass re-runs the contact solve, so a
       body pushed out of a wall can end the step overlapping a neighbour; that is
       the same single-pass trade the solver itself makes.) */
    cgl_phys2d__capsules(w);
#endif
    cgl_phys2d__launch(w); /* after the solve: post-impact speeds drive the hop */
    w->step++;
}

/* -------------------------------------------------------------------------- */
/* springs                                                                    */
/* -------------------------------------------------------------------------- */

/** Shared validation for `_add` and `_set`. Returns false and counts a refusal. */
#if CGL_PHYS2D_MAX_SPRINGS > 0
static bool cgl_phys2d__spring_valid(const cgl_phys2d_t *w, const cgl_phys2d_spring_t *s)
{
    bool ok;

    ok = (s != NULL) && (s->a >= 0) && (s->b >= 0) && (s->a != s->b) &&
         (s->rest >= 0) && (s->a < (int16_t)w->count) && (s->b < (int16_t)w->count);
    if (!ok)
    {
        s_spring_rejected++;
    }
    return ok;
}
#endif

int cgl_phys2d_spring_add(cgl_phys2d_t *w, const cgl_phys2d_spring_t *s)
{
#if CGL_PHYS2D_MAX_SPRINGS > 0
    uint16_t si;

    if (!cgl_phys2d__spring_valid(w, s))
    {
        return -1;
    }
    for (si = 0u; si < (uint16_t)CGL_PHYS2D_MAX_SPRINGS; si++)
    {
        if (w->spring[si].a < 0)
        {
            w->spring[si] = *s;
            w->spring_count++;
            return (int)si;
        }
    }
    /* The pool is full. That is a refusal like any other (and, unlike a full body
       pool, it is *always* a configuration error rather than a cull artefact): the
       caller asked for a link and did not get one. */
    s_spring_rejected++;
    return -1;
#else
    /* No pool in this build. Counting the refusal rather than compiling the call
       out is what keeps `CGL_PHYS2D_MAX_SPRINGS` a value a caller can change
       without touching its own code -- and it makes a build that calls the API
       without enabling the pool *say so* instead of silently doing nothing. */
    (void)w;
    (void)s;
    s_spring_rejected++;
    return -1;
#endif
}

bool cgl_phys2d_spring_set(cgl_phys2d_t *w, uint16_t i, const cgl_phys2d_spring_t *s)
{
#if CGL_PHYS2D_MAX_SPRINGS > 0
    if (i >= (uint16_t)CGL_PHYS2D_MAX_SPRINGS)
    {
        s_spring_rejected++;
        return false;
    }
    if (!cgl_phys2d__spring_valid(w, s))
    {
        return false;
    }
    /* A slot that was free stays free-counted correctly: `_set` may activate a
       free slot, but never a *different* one. */
    if (w->spring[i].a < 0)
    {
        w->spring_count++;
    }
    w->spring[i] = *s;
    return true;
#else
    (void)w;
    (void)i;
    (void)s;
    s_spring_rejected++;
    return false;
#endif
}

bool cgl_phys2d_spring_remove(cgl_phys2d_t *w, uint16_t i)
{
#if CGL_PHYS2D_MAX_SPRINGS > 0
    if ((i >= (uint16_t)CGL_PHYS2D_MAX_SPRINGS) || (w->spring[i].a < 0))
    {
        return false; /* nothing there. Removing nothing is not a refusal */
    }
    w->spring[i].a = -1;
    w->spring_count--;
    return true;
#else
    (void)w;
    (void)i;
    return false;
#endif
}

uint16_t cgl_phys2d_spring_count(const cgl_phys2d_t *w)
{
#if CGL_PHYS2D_MAX_SPRINGS > 0
    return w->spring_count;
#else
    (void)w;
    return 0u;
#endif
}

const cgl_phys2d_spring_t *cgl_phys2d_spring_at(const cgl_phys2d_t *w, uint16_t i)
{
#if CGL_PHYS2D_MAX_SPRINGS > 0
    if ((i >= (uint16_t)CGL_PHYS2D_MAX_SPRINGS) || (w->spring[i].a < 0))
    {
        return NULL;
    }
    return &w->spring[i];
#else
    (void)w;
    (void)i;
    return NULL;
#endif
}

/* -------------------------------------------------------------------------- */
/* capsules                                                                   */
/* -------------------------------------------------------------------------- */

/** Shared validation for `_add` and `_set`. Returns false and counts a refusal. */
#if CGL_PHYS2D_MAX_CAPSULES > 0
static bool cgl_phys2d__capsule_valid(const cgl_phys2d_capsule_t *c)
{
    bool ok;

    ok = (c != NULL) && (c->r >= 0) && (c->r <= CGL_PHYS2D_CAPSULE_MAX_R_Q4) &&
         (c->x0 >= -CGL_PHYS2D_CAPSULE_LIMIT_Q4) && (c->x0 <= CGL_PHYS2D_CAPSULE_LIMIT_Q4) &&
         (c->x1 >= -CGL_PHYS2D_CAPSULE_LIMIT_Q4) && (c->x1 <= CGL_PHYS2D_CAPSULE_LIMIT_Q4) &&
         (c->y0 >= -CGL_PHYS2D_CAPSULE_LIMIT_Q4) && (c->y0 <= CGL_PHYS2D_CAPSULE_LIMIT_Q4) &&
         (c->y1 >= -CGL_PHYS2D_CAPSULE_LIMIT_Q4) && (c->y1 <= CGL_PHYS2D_CAPSULE_LIMIT_Q4);
    if (!ok)
    {
        s_capsule_rejected++;
    }
    return ok;
}
#endif

int cgl_phys2d_capsule_add(cgl_phys2d_t *w, const cgl_phys2d_capsule_t *c)
{
#if CGL_PHYS2D_MAX_CAPSULES > 0
    uint16_t ci;

    if (!cgl_phys2d__capsule_valid(c))
    {
        return -1;
    }
    for (ci = 0u; ci < (uint16_t)CGL_PHYS2D_MAX_CAPSULES; ci++)
    {
        if (w->capsule[ci].r < 0)
        {
            w->capsule[ci] = *c;
            w->capsule_count++;
            return (int)ci;
        }
    }
    /* Full pool: a refusal like any other. There is no "the level did not fit"
       artefact to shrug off here, the caller asked for a wall and did not get one. */
    s_capsule_rejected++;
    return -1;
#else
    (void)w;
    (void)c;
    s_capsule_rejected++;
    return -1;
#endif
}

bool cgl_phys2d_capsule_set(cgl_phys2d_t *w, uint16_t i, const cgl_phys2d_capsule_t *c)
{
#if CGL_PHYS2D_MAX_CAPSULES > 0
    if (i >= (uint16_t)CGL_PHYS2D_MAX_CAPSULES)
    {
        s_capsule_rejected++;
        return false;
    }
    if (!cgl_phys2d__capsule_valid(c))
    {
        return false;
    }
    /* `_set` may activate a free slot, but never a *different* one. */
    if (w->capsule[i].r < 0)
    {
        w->capsule_count++;
    }
    w->capsule[i] = *c;
    return true;
#else
    (void)w;
    (void)i;
    (void)c;
    s_capsule_rejected++;
    return false;
#endif
}

bool cgl_phys2d_capsule_remove(cgl_phys2d_t *w, uint16_t i)
{
#if CGL_PHYS2D_MAX_CAPSULES > 0
    if ((i >= (uint16_t)CGL_PHYS2D_MAX_CAPSULES) || (w->capsule[i].r < 0))
    {
        return false; /* nothing there. Removing nothing is not a refusal */
    }
    w->capsule[i].r = -1;
    w->capsule_count--;
    return true;
#else
    (void)w;
    (void)i;
    return false;
#endif
}

uint16_t cgl_phys2d_capsule_count(const cgl_phys2d_t *w)
{
#if CGL_PHYS2D_MAX_CAPSULES > 0
    return w->capsule_count;
#else
    (void)w;
    return 0u;
#endif
}

const cgl_phys2d_capsule_t *cgl_phys2d_capsule_at(const cgl_phys2d_t *w, uint16_t i)
{
#if CGL_PHYS2D_MAX_CAPSULES > 0
    if ((i >= (uint16_t)CGL_PHYS2D_MAX_CAPSULES) || (w->capsule[i].r < 0))
    {
        return NULL;
    }
    return &w->capsule[i];
#else
    (void)w;
    (void)i;
    return NULL;
#endif
}

/* -------------------------------------------------------------------------- */
/* time scale                                                                 */
/* -------------------------------------------------------------------------- */

void cgl_phys2d_set_time_scale(cgl_phys2d_t *w, uint16_t scale_q8)
{
    if (scale_q8 > (uint16_t)CGL_PHYS2D_TIME_ONE)
    {
        scale_q8 = (uint16_t)CGL_PHYS2D_TIME_ONE;
        s_time_clamped++;
    }
    w->time_scale = scale_q8;
}

uint16_t cgl_phys2d_time_scale(const cgl_phys2d_t *w)
{
    return w->time_scale;
}

uint16_t cgl_phys2d_time_accum(const cgl_phys2d_t *w)
{
    return w->time_accum;
}

uint8_t cgl_phys2d_advance(cgl_phys2d_t *w)
{
    uint32_t acc = (uint32_t)w->time_accum + (uint32_t)w->time_scale;
    uint8_t ran = 0u;

    /* `while` and not `if`: the loop is what the accumulator *means*, and it runs
       at most once only because `cgl_phys2d_set_time_scale()` closes the range at
       real time. Reading it as "0..N" is the point; the invariant is the comment
       above `CGL_PHYS2D_TIME_ONE`. */
    while (acc >= (uint32_t)CGL_PHYS2D_TIME_ONE)
    {
        acc -= (uint32_t)CGL_PHYS2D_TIME_ONE;
        cgl_phys2d_step(w);
        ran++;
    }
    w->time_accum = (uint16_t)acc;
    return ran;
}
