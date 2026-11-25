// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    board_key.c
  * @brief   On-board user key (PC13): debounce + short/long press state machine.
  *
  *  The state machine has only two levels (stable / raw_last) and three
  *  timers, all advanced by poll(dt_ms) -- no interrupts, no HAL_Delay, no
  *  blocking of the main loop.
  *
  *  PC13's electrical wiring and pin configuration both live in the project's
  *  .ioc (the pull resistor and the active level are board wiring) and are
  *  configured by the CubeMX-generated MX_GPIO_Init(); BOARD_KEY_PRESSED_LEVEL
  *  in the project's BSP/board.h carries the polarity. This file only handles
  *  the state machine, so it is the same code on every board.
  ******************************************************************************
  */
#include "board_key.h"
#include "board.h"

typedef struct
{
    uint8_t stable;     /**< debounced state: 1 = held down                    */
    uint8_t raw_last;   /**< the previous raw level                            */
    uint32_t raw_ms;    /**< how long the current raw level has been held      */
    uint32_t hold_ms;   /**< time since the debounced press was confirmed      */
    uint32_t repeat_ms; /**< time since the last repeat                        */
    uint8_t long_sent;  /**< LONG has already been sent (once per press)       */
    uint8_t click_armed;/**< a short release is waiting for a partner; the window
                               clears it when it closes, so the age below can never
                               re-arm one that already expired                */
    uint16_t click_ms;  /**< ms since that release, only meaningful while armed
                               and never allowed to exceed the window         */
    uint8_t presses;
    uint16_t doubles;   /**< double taps seen (wraps; an observation counter)  */
} key_state_t;

static key_state_t s_key;

void board_key_reset_state(void)
{
    s_key.stable = 0u;
    s_key.raw_last = 0u;
    s_key.raw_ms = 0u;
    s_key.hold_ms = 0u;
    s_key.repeat_ms = 0u;
    s_key.long_sent = 0u;
    s_key.click_armed = 0u;
    s_key.click_ms = 0u;
    s_key.presses = 0u;
    s_key.doubles = 0u;
}

void board_key_init(void)
{
    /* PC13 has already been configured by the CubeMX-generated MX_GPIO_Init()
       (see the .ioc, and the schematic note in the project's BSP/board.h); this
       does not touch any pin configuration, it only resets the state machine. */
    board_key_reset_state();
}

/** Raw level: 1 = held down. */
static uint8_t key__raw(void)
{
    return (HAL_GPIO_ReadPin(BOARD_KEY_PORT, BOARD_KEY_PIN) == BOARD_KEY_PRESSED_LEVEL) ? 1u : 0u;
}

board_key_event_t board_key_poll(uint32_t dt_ms)
{
    board_key_event_t ev = BOARD_KEY_NONE;
    uint8_t raw = key__raw();

    /* --- 1) debounce: the level has to stay stable for BOARD_KEY_DEBOUNCE_MS
       before it is believed ------------------------------------------------
       This uses "hold duration" rather than "sample count", so when the upper
       layer drops the frame rate from 60 to 20 the debounce window is still
       20 ms and no retuning is needed. */
    if (raw == s_key.raw_last)
    {
        s_key.raw_ms += dt_ms;
    }
    else
    {
        s_key.raw_last = raw;
        s_key.raw_ms = 0u;
    }

    if ((s_key.raw_ms >= BOARD_KEY_DEBOUNCE_MS) && (s_key.stable != raw))
    {
        s_key.stable = raw;
        if (raw != 0u)
        {
            s_key.presses++;
            s_key.hold_ms = 0u;
            s_key.repeat_ms = 0u;
            s_key.long_sent = 0u;
            ev = BOARD_KEY_DOWN;
        }
        else
        {
            /* --- release: UP, or DOUBLE when this press closes a pair --------
               This is the **only** place that decides whether a press was a tap,
               and therefore the only place that decides whether it may pair. Both
               halves of that decision are here, deliberately, and nowhere else:
               `long_sent` says the press was a hold (a hold is a hold -- letting it
               pair would turn "press and hold, then press once more" into an
               accidental double tap), and `click_armed` says a previous release is
               still inside its window (the window clears the flag itself, step 3, so
               there is no age comparison here and no way for two copies of the same
               rule to disagree).

               Doing it at the release rather than on the press is also what makes
               `click_ms` meaningful: the release is the first moment "this was a
               tap" is known, and therefore the timestamp a partner is measured from. */
            if ((s_key.long_sent == 0u) && (s_key.click_armed != 0u))
            {
                s_key.click_armed = 0u;
                s_key.doubles++;
                ev = BOARD_KEY_DOUBLE;
            }
            else
            {
                /* Arms only a short press; a hold consumes the pending partner
                   instead of adding one. */
                s_key.click_armed = (uint8_t)((s_key.long_sent == 0u) ? 1u : 0u);
                ev = BOARD_KEY_UP;
            }
            /* The gap restarts here: this release is the timestamp a partner is
               measured from, which is why the window is release-to-press. */
            s_key.click_ms = 0u;
        }
    }

    /* --- 2) timing while held: long press + repeat ------------------------- */
    if (s_key.stable != 0u)
    {
        s_key.hold_ms += dt_ms;

        if (s_key.long_sent == 0u)
        {
            if (s_key.hold_ms >= BOARD_KEY_LONG_MS)
            {
                s_key.long_sent = 1u;
                s_key.repeat_ms = 0u;
                /* Note what is **not** here: no `click_armed = 0`. A hold cannot be
                   half a double tap, but that is enforced once, at the release,
                   where `long_sent` is read -- not here as well. Two copies of one
                   rule is how they come to disagree: with both in place, deleting
                   either one still passes every test here, which is exactly the
                   shape of code where the next edit removes the wrong one. */
                ev = BOARD_KEY_LONG;
            }
        }
        else
        {
            s_key.repeat_ms += dt_ms;
            if (s_key.repeat_ms >= BOARD_KEY_REPEAT_MS)
            {
                s_key.repeat_ms = 0u;
                ev = BOARD_KEY_REPEAT;
            }
        }
    }
    /* --- 3) the double-tap window: how long ago was that release? ----------- */
    /* Runs only while the key is **up**, and **drops** the partner when the window
       closes instead of letting a counter run past it. That is the whole reason the
       window is a flag plus an age rather than just an age: an age kept counting in
       a uint16_t would wrap back under BOARD_KEY_DOUBLE_MS and re-arm a partner
       that expired minutes ago -- a phantom double tap out of nowhere. (This is not
       hypothetical: clamping the age *at* the window instead, which looks
       equivalent, makes the release test `age <= DOUBLE_MS` true forever, and the
       window then never expires at all. tests/board_key_host_test.c pins both.)

       The comparison is `>`, not `>=`, so a partner arriving at exactly
       BOARD_KEY_DOUBLE_MS still pairs. */
    else if (s_key.click_armed != 0u)
    {
        /* uint32_t intermediate: a large dt_ms must not wrap the uint16_t age. */
        const uint32_t gap = (uint32_t)s_key.click_ms +
                             ((dt_ms > 0xFFFFu) ? 0xFFFFu : dt_ms);

        if (gap > (uint32_t)BOARD_KEY_DOUBLE_MS)
        {
            s_key.click_armed = 0u; /* too late; this release will never be answered */
        }
        else
        {
            s_key.click_ms = (uint16_t)gap;
        }
    }

    return ev;
}

bool board_key_is_down(void)
{
    return s_key.stable != 0u;
}

uint32_t board_key_hold_ms(void)
{
    return s_key.hold_ms;
}

uint32_t board_key_presses(void)
{
    return s_key.presses;
}

uint32_t board_key_doubles(void)
{
    return s_key.doubles;
}
