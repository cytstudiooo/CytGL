// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    board_key_host_test.c
  * @brief   PC-side test of the on-board key state machine (board_key.c), with
  *          the double-tap window as the subject.
  *
  *  Why this file exists at all
  *  -------------------------
  *  `board_key.c` is the only part of the input path that lives **below** the
  *  framework, and nothing in `tests/` linked it before: its `board.h` pulls in one
  *  specific STM32 project's CubeMX symbols. So the gesture the whole "tap moves,
  *  double tap opens" design rests on -- including the rule that the double tap
  *  **replaces** the second release -- was otherwise asserted only by the showcase
  *  test, which drives the *page* with hand-written `cgl_event_t`s and so cannot
  *  tell a correct detector from a plausible one. `tests/stub_bsp/board.h` supplies
  *  the three pin macros and a controllable `HAL_GPIO_ReadPin`, which lets the
  *  **real** board_key.c be compiled and linked here.
  *
  *  Time model
  *  ---------
  *  Everything is counted in **frames of FRAME_MS**, not in milliseconds, because
  *  the machine is driven by elapsed time and every threshold in it is compared
  *  against an accumulator that advances one frame at a time. Using 10 ms frames
  *  makes every threshold an exact multiple (debounce 2, long 60, repeat 20,
  *  window 30), so a test can say "29 frames" or "30 frames" and mean something
  *  precise instead of approximately.
  *
  *  Confirmed transitions cost three frames, not one: the frame that sees the new
  *  level only records it (`raw_ms = 0`), and the edge is believed once `raw_ms`
  *  has reached the debounce window. `press()`/`release()` below hide that, and
  *  `collect()` shows it.
  *
  *  What is asserted
  *  ---------------
  *    - the debounce gates both edges;
  *    - a short press is DOWN + UP, a hold is DOWN + LONG + REPEAT + UP (unchanged);
  *    - a double tap is DOWN, UP, DOWN, **DOUBLE** -- the second UP is *replaced*,
  *      not followed. Load-bearing: a page treating UP as an action would otherwise
  *      apply it twice to a single gesture;
  *    - the window is inclusive **at exactly** BOARD_KEY_DOUBLE_MS and expired one
  *      frame later, so "<=" vs "<" is pinned from both sides;
  *    - a hold is never half a double tap, and it *cancels* a partner already
  *      waiting ("tap, then rest a finger on it" must not become a double tap);
  *    - a completed pair does not absorb the next tap;
  *    - and the window counter saturating means a long idle cannot wrap back into a
  *      phantom pair.
  *
  *  Build: `tests/CMakeLists.txt` (`board_key_test`).
  ******************************************************************************
  */
#include <stdio.h>

#include "board.h"
#include "board_key.h"

/* The stubbed pin. 1 = held down. Defined here because board_key.c only declares
   it (through the stub board.h) -- the test is what drives it. */
int board_key_test_level = 0;

int HAL_GPIO_ReadPin(board_gpio_port_t *port, uint16_t pin)
{
    (void)port;
    (void)pin;
    return board_key_test_level;
}

static int s_fails;

#define CHECK(cond, ...)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            (void)printf("  FAIL: ");                                          \
            (void)printf(__VA_ARGS__);                                         \
            (void)printf("   [%s:%d]\n", __FILE__, __LINE__);                  \
            s_fails++;                                                         \
        }                                                                      \
    } while (0)

/** One frame of simulated time. Every threshold divides by this exactly. */
#define FRAME_MS 10u
#define DEBOUNCE_FRAMES ((BOARD_KEY_DEBOUNCE_MS + FRAME_MS - 1u) / FRAME_MS)
#define DOUBLE_FRAMES ((BOARD_KEY_DOUBLE_MS + FRAME_MS - 1u) / FRAME_MS)

#define MAX_EVENTS 32

/* --------------------------------------------------------------------------
 * Driving the machine
 * ------------------------------------------------------------------------ */

/** Poll `n` frames, appending every event produced. Returns how many were seen. */
static int collect(uint32_t frames, board_key_event_t *out, int cap)
{
    int n = 0;
    uint32_t i;

    for (i = 0u; i < frames; i++)
    {
        const board_key_event_t ev = board_key_poll(FRAME_MS);

        if (ev != BOARD_KEY_NONE)
        {
            if (n < cap)
            {
                out[n++] = ev;
            }
        }
    }
    return n;
}

/** Poll until something happens or the budget runs out. Returns the event, or NONE. */
static board_key_event_t wait_event(uint32_t max_frames)
{
    board_key_event_t last = BOARD_KEY_NONE;
    uint32_t i;

    for (i = 0u; i < max_frames; i++)
    {
        const board_key_event_t ev = board_key_poll(FRAME_MS);

        if (ev != BOARD_KEY_NONE)
        {
            last = ev;
        }
    }
    return last;
}

/** Drive the key down and wait for the confirmed DOWN. */
static void press(void)
{
    board_key_test_level = 1;
    (void)wait_event(DEBOUNCE_FRAMES + 2u);
}

/** Drive the key up and return the event the release produced. */
static board_key_event_t let_go(void)
{
    board_key_test_level = 0;
    return wait_event(DEBOUNCE_FRAMES + 2u);
}

/** Advance `frames` frames without changing the level. */
static void idle(uint32_t frames)
{
    (void)collect(frames, NULL, 0);
}

/** One complete short press: DOWN ... UP. */
static board_key_event_t tap(void)
{
    press();
    return let_go();
}

/** Count how many times `kind` appears in `evs`. */
static int count_of(const board_key_event_t *evs, int n, board_key_event_t kind)
{
    int i;
    int hits = 0;

    for (i = 0; i < n; i++)
    {
        if (evs[i] == kind)
        {
            hits++;
        }
    }
    return hits;
}

static const char *name_of(board_key_event_t e)
{
    switch (e)
    {
    case BOARD_KEY_NONE:   return "NONE";
    case BOARD_KEY_DOWN:   return "DOWN";
    case BOARD_KEY_LONG:   return "LONG";
    case BOARD_KEY_REPEAT: return "REPEAT";
    case BOARD_KEY_UP:     return "UP";
    case BOARD_KEY_DOUBLE: return "DOUBLE";
    default:               return "?";
    }
}

/* -------------------------------------------------------------------------- */
/* 1) the pre-existing behaviour must be untouched                              */
/* -------------------------------------------------------------------------- */
static void test_basics(void)
{
    board_key_event_t evs[MAX_EVENTS];
    int n;

    (void)printf("\n== A) debounce, short press, hold: unchanged ==\n");
    board_key_reset_state();
    board_key_test_level = 0;

    /* The level changes; the first frame only records it. */
    board_key_test_level = 1;
    n = collect(1u, evs, MAX_EVENTS);
    CHECK(n == 0, "the frame that sees a new level reports nothing (got %d)", n);
    n = collect(DEBOUNCE_FRAMES, evs, MAX_EVENTS);
    CHECK(n == 1 && evs[0] == BOARD_KEY_DOWN,
          "and the edge is believed once the debounce window has passed (%s)",
          (n > 0) ? name_of(evs[0]) : "nothing");

    /* A partial hold: still nothing. */
    n = collect(10u, evs, MAX_EVENTS);
    CHECK(n == 0, "100 ms of holding produces no event yet (long is %u ms)",
          (unsigned)BOARD_KEY_LONG_MS);

    /* The release edge is debounced the same way. */
    board_key_test_level = 0;
    n = collect(1u, evs, MAX_EVENTS);
    CHECK(n == 0, "the release edge is debounced too");
    n = collect(DEBOUNCE_FRAMES, evs, MAX_EVENTS);
    CHECK(n == 1 && evs[0] == BOARD_KEY_UP, "then confirmed as UP (%s)",
          (n > 0) ? name_of(evs[0]) : "nothing");

    /* A hold: exactly one LONG, then REPEAT on the period. Deliberately **not**
       preceded by a reset: `board_key_presses()` counts since power-up, and
       resetting here would silently make the final assertion vacuous. */
    press();
    n = collect((BOARD_KEY_LONG_MS / FRAME_MS) + 2u, evs, MAX_EVENTS);
    CHECK(count_of(evs, n, BOARD_KEY_LONG) == 1,
          "a hold reports LONG exactly once (%d times in %d events)",
          count_of(evs, n, BOARD_KEY_LONG), n);
    n = collect(30u, evs, MAX_EVENTS); /* 300 ms > the 200 ms repeat period */
    CHECK(count_of(evs, n, BOARD_KEY_REPEAT) >= 1,
          "then REPEAT on the %u ms period (%d times)",
          (unsigned)BOARD_KEY_REPEAT_MS, count_of(evs, n, BOARD_KEY_REPEAT));
    CHECK(let_go() == BOARD_KEY_UP, "and the release is still an ordinary UP");

    CHECK(board_key_presses() == 2u, "two presses were counted (%u)",
          (unsigned)board_key_presses());
    CHECK(board_key_doubles() == 0u, "and neither was a double tap (%u)",
          (unsigned)board_key_doubles());
    (void)printf("    A  debounce on both edges; tap = DOWN+UP; hold = "
                 "DOWN+LONG+REPEAT+UP\n");
}

/* -------------------------------------------------------------------------- */
/* 2) the double tap, and the rule that it REPLACES the second release          */
/* -------------------------------------------------------------------------- */
static void test_double(void)
{
    board_key_event_t ev;
    board_key_reset_state();
    board_key_test_level = 0;

    (void)printf("\n== B) a double tap is DOWN, UP, DOWN, DOUBLE -- one UP ==\n");

    press();
    CHECK(let_go() == BOARD_KEY_UP, "a lone tap's release is an ordinary UP");

    idle(4u);
    press();
    ev = let_go();
    CHECK(ev == BOARD_KEY_DOUBLE,
          "the second tap inside the window closes the pair with DOUBLE, not UP "
          "(got %s) -- this is what keeps one tap action per double tap",
          name_of(ev));
    CHECK(board_key_doubles() == 1u, "one double tap counted (%u)",
          (unsigned)board_key_doubles());

    /* A third tap must not pair with the pair that just completed. */
    ev = tap();
    CHECK(ev == BOARD_KEY_UP,
          "the next tap after a completed pair is a plain UP again (got %s)",
          name_of(ev));
    CHECK(board_key_doubles() == 1u, "and did not inflate the count (%u)",
          (unsigned)board_key_doubles());

    /* Two complete pairs in a row: the machine re-arms. */
    (void)tap();
    idle(4u);
    (void)tap();
    CHECK(board_key_doubles() == 2u, "two pairs in a row are both recognised (%u)",
          (unsigned)board_key_doubles());

    /* The exact event sequence of one whole double tap. Collected from a single
       continuous run -- two separate collects would each start after their own
       press had already been consumed, and can silently miss the event in
       between. The property being pinned is the full sequence:
       DOWN, UP, DOWN, DOUBLE -- i.e. exactly one UP for the pair, and no UP
       in front of the DOUBLE. */
    board_key_reset_state();
    {
        board_key_event_t got[MAX_EVENTS];
        int i;
        int n = 0;

        board_key_test_level = 1;                                        /* tap 1 down */
        n += collect(DEBOUNCE_FRAMES + 1u, got + n, MAX_EVENTS - n);
        board_key_test_level = 0;                                        /* tap 1 up */
        n += collect(DEBOUNCE_FRAMES + 1u, got + n, MAX_EVENTS - n);
        n += collect(4u, got + n, MAX_EVENTS - n);                    /* the gap */
    board_key_test_level = 1;                                        /* tap 2 down */
        n += collect(DEBOUNCE_FRAMES + 1u, got + n, MAX_EVENTS - n);
        board_key_test_level = 0;                                        /* tap 2 up */
        n += collect(DEBOUNCE_FRAMES + 1u, got + n, MAX_EVENTS - n);

        (void)printf("    B  one double tap produced:");
        for (i = 0; i < n; i++)
        {
            (void)printf(" %s", name_of(got[i]));
        }
        (void)printf("\n");
        CHECK(n == 4 && got[0] == BOARD_KEY_DOWN && got[1] == BOARD_KEY_UP &&
                  got[2] == BOARD_KEY_DOWN && got[3] == BOARD_KEY_DOUBLE,
              "a whole double tap is DOWN, UP, DOWN, DOUBLE -- exactly one UP for "
              "the pair, and no UP in front of the DOUBLE");
        CHECK(board_key_doubles() == 1u, "and it counted as one double tap (%u)",
              (unsigned)board_key_doubles());
    }
    (void)printf("    B  DOUBLE replaces the second UP; a completed pair does not "
                 "absorb the next tap\n");
}

/* The window closes after this many idle frames between the two taps.
   *
   * Derived rather than guessed, because a self-calibrating sweep ("find the last
   * idle count that pairs") cannot tell a correct boundary from one that is off by
   * one -- and an off-by-one here is invisible, because the sweep simply reports the
   * new number. Pinning the exact value is what makes `>` vs `>=` a real
   * distinction.
   *
* The accounting, in frames of FRAME_MS. `press()` and `let_go()` each poll
 * DEBOUNCE_FRAMES + 1 frames, because the edge is *recorded* a frame before it is
 * believed. The window only runs while the key is up, so of those frames exactly
 * DEBOUNCE_FRAMES land inside it on each side of the gap -- the release tail of the
 * first tap and the press head of the second -- and the `idle(n)` in between
 * contributes n.
 *
 * The largest n that still pairs is therefore DOUBLE_FRAMES - 2*DEBOUNCE_FRAMES: the
 * helpers eat 2 frames of window on each side before `idle` is even called.
 */
#define TAP_HELPER_OVERHEAD (2u * DEBOUNCE_FRAMES)
#define EXPECTED_LAST_IDLE (DOUBLE_FRAMES - TAP_HELPER_OVERHEAD)

/* -------------------------------------------------------------------------- */
/* 3) the window boundary, pinned from both sides                               */
/* -------------------------------------------------------------------------- */
static void test_window(void)
{
    uint32_t idle_frames;
    int last_paired = -1;
    int closed_at = -1;

    board_key_reset_state();
    board_key_test_level = 0;

    (void)printf("\n== C) the %u ms window, and where it actually closes ==\n",
                 (unsigned)BOARD_KEY_DOUBLE_MS);

    /* Sweep to find the boundary... */
    for (idle_frames = 0u; idle_frames <= EXPECTED_LAST_IDLE + 4u; idle_frames++)
    {
        board_key_reset_state();
        (void)tap();
        idle(idle_frames);
        (void)tap();
        if (board_key_doubles() == 1u)
        {
            last_paired = (int)idle_frames;
        }
        else
        {
            closed_at = (int)idle_frames;
            break;
        }
    }

(void)printf("    C  last idle that pairs: %d, closes at %d (expected %u)\n",
                 last_paired, closed_at, (unsigned)EXPECTED_LAST_IDLE);

    /* ...then assert the boundary is exactly where it must be, so an off-by-one in
       the comparison is caught rather than absorbed by the sweep. */
    CHECK(closed_at == (int)EXPECTED_LAST_IDLE + 1,
          "the window closes at idle %d, expected %u -- an inclusive boundary means "
          "%u still pairs and one more does not",
          closed_at, (unsigned)(EXPECTED_LAST_IDLE + 1u), (unsigned)EXPECTED_LAST_IDLE);

    /* Well inside the window: still pairs. */
    board_key_reset_state();
    (void)tap();
    idle(1u);
    (void)tap();
    CHECK(board_key_doubles() == 1u, "a partner 1 frame after the release pairs (%u)",
          (unsigned)board_key_doubles());

    /* And the count really is a tap gesture, not a coincidence of arithmetic. */
    CHECK(board_key_presses() >= 2u, "the two taps were counted as presses (%u)",
          (unsigned)board_key_presses());
    (void)printf("    C  inside pairs, outside does not, boundary pinned exactly\n");
}

/* -------------------------------------------------------------------------- */
/* 4) a hold is never half a double tap                                         */
/* -------------------------------------------------------------------------- */
static void test_hold_cancels(void)
{
    board_key_event_t ev;

    board_key_reset_state();
    board_key_test_level = 0;

    (void)printf("\n== D) a hold cancels a waiting partner instead of pairing ==\n");

    /* Tap, then hold: the release of that hold must not complete a pair with the
       tap. This is the case that fires if the LONG path does not clear the armed
       partner -- "tap, then rest your finger on it" is not a double tap. */
    (void)tap();
    idle(4u);
    press();
    idle(BOARD_KEY_LONG_MS / FRAME_MS);
    ev = let_go();
    CHECK(ev == BOARD_KEY_UP,
          "a tap followed by a hold ends in UP, not DOUBLE (got %s)", name_of(ev));
    CHECK(board_key_doubles() == 0u, "and nothing was counted (%u)",
          (unsigned)board_key_doubles());

    /* Hold, then tap: the hold must not have armed anything. */
    board_key_reset_state();
    press();
    idle(BOARD_KEY_LONG_MS / FRAME_MS);
    (void)let_go();
    idle(2u);
    ev = tap();
    CHECK(ev == BOARD_KEY_UP,
          "a hold followed by a tap is not a double tap either (got %s)", name_of(ev));

    /* But two ordinary taps after a hold still pair: the machine re-arms. */
    (void)tap();
    idle(4u);
    (void)tap();
    CHECK(board_key_doubles() == 1u,
          "and the next two taps after a hold do pair (%u)",
          (unsigned)board_key_doubles());
    (void)printf("    D  tap+hold and hold+tap neither pair; the machine still re-arms\n");
}

/* -------------------------------------------------------------------------- */
/* 5) the saturation that keeps a long idle from re-arming a phantom pair       */
/* -------------------------------------------------------------------------- */
static void test_saturation(void)
{
    board_key_reset_state();
    board_key_test_level = 0;

    (void)printf("\n== E) a long idle cannot wrap back into a phantom pair ==\n");

    /* The window counter is a uint16_t. Were it allowed to keep counting past the
       window it would wrap to a small value and re-arm a partner that expired
       minutes ago. Idle far past one full wrap (65535 ms) and then tap: this must
       be two plain taps. */
    (void)tap();
    idle(7000u); /* 70 s */
    (void)tap();
    CHECK(board_key_doubles() == 0u,
          "after 70 s of idle the tap is a plain tap, not a phantom pair (%u)",
          (unsigned)board_key_doubles());
    (void)printf("    E  70 s idle then a tap: no phantom double tap\n");
}

int main(void)
{
    (void)printf("board_key: debounce, hold, and the double-tap window\n");

    test_basics();
    test_double();
    test_window();
    test_hold_cancels();
    test_saturation();

    if (s_fails == 0)
    {
        (void)printf("\nall checks passed\n");
        return 0;
    }
    (void)printf("\n%d checks failed.\n", s_fails);
    return 1;
}