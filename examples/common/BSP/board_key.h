// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    board_key.h
  * @brief   On-board user key (PC13): debounce + short/long press state machine.
  *
  *  The pin, its pull resistor and which level means "pressed" are board wiring,
  *  so they live in the project's BSP/board.h (BOARD_KEY_PORT / BOARD_KEY_PIN /
  *  BOARD_KEY_PRESSED_LEVEL). Nothing here is board specific: this is the same
  *  state machine on every board.
  *
  *  Why "polling" instead of an EXTI interrupt
  *  ------------------------------
  *  This project has no RTOS, and the main loop is naturally speed limited by
  *  SPI bandwidth (~40..60 Hz). On that cadence a key with 20 ms of debounce
  *  is seen at most 1..2 frames late, which the eye cannot notice; an
  *  interrupt scheme would in addition have to deal with NVIC priorities,
  *  contention with the DMA interrupt, and the problem of "touching UI state
  *  inside an interrupt" -- the gain is 0 and the risk is not small.
  *
  *  * But events are still **queued first and dispatched only at a frame
  *  boundary** (cgl_screen_post_event): the key scan may happen anywhere in
  *  the loop, while the UI sees events only at a fixed point within a frame.
  *  Once those two things are separated, "handling a key press halfway through
  *  drawing" becomes impossible.
  *
  *  Usage (in the app's frame loop, before cgl_screen_frame):
  *
  *      for (;;) {
  *          uint32_t dt = ...;
  *          board_key_event_t ev = board_key_poll(dt);
  *          if (ev != BOARD_KEY_NONE) cgl_screen_post_event(&screen, &(cgl_event_t){...});
  *          cgl_screen_frame(&screen, dt);
  *      }
  *
*  Events (the complete timeline of one key press):
 *
 *      press    DOWN --(600 ms)--> LONG --(every 200 ms)--> REPEAT --> ...
 *      release  UP
 *
 *  Short press = DOWN + UP; long press = DOWN + LONG (+ REPEAT...) + UP.
 *  Pages use these four events to implement single-key interaction such as
 *  "short press moves, long press confirms".
 *
 *  A **double tap** is two short presses whose releases are no more than
 *  BOARD_KEY_DOUBLE_MS apart. It is recognised **here**, at the only layer that
 *  knows the timing, and reported as BOARD_KEY_DOUBLE -- which *replaces* the
 *  second UP, so one double tap is DOWN, UP, DOWN, DOUBLE:
 *
 *      tap   DOWN UP          -> one action
 *      2xtap DOWN UP DOWN DOUBLE -> one action, then a different one
 *
 *  The replacement is the whole point. If the second UP were posted as well, a
 *  page acting on UP would have applied its tap action twice before the double
 *  tap could mean anything -- and a page that has to undo that (by remembering
 *  where the cursor was) is a page whose correctness depends on a gesture it
 *  cannot see the end of.
  ******************************************************************************
 */
#ifndef BOARD_KEY_H
#define BOARD_KEY_H

#include <stdint.h>
#include <stdbool.h>

/** The result of one scan. At most one event is returned per frame (the key's
    physical state machine does not need more). */
typedef enum
{
    BOARD_KEY_NONE = 0,  /**< no new event this frame                          */
    BOARD_KEY_DOWN,      /**< debounce confirmed a press                       */
    BOARD_KEY_LONG,      /**< held longer than BOARD_KEY_LONG_MS, sent once     */
    BOARD_KEY_REPEAT,    /**< repeat while the long press is held, once every
                              BOARD_KEY_REPEAT_MS                              */
    BOARD_KEY_UP,        /**< released                                         */
    /**
     * The second release of a **double tap** (see BOARD_KEY_DOUBLE_MS). It
     * **replaces** that release's BOARD_KEY_UP: the two short presses produce
     * DOWN, UP, DOWN, DOUBLE and no second UP, so a page that treats a tap as one
     * action cannot have that action applied twice by one double tap.
     */
    BOARD_KEY_DOUBLE
} board_key_event_t;

/** Debounce window: the level must stay stable this long to be believed. */
#define BOARD_KEY_DEBOUNCE_MS 20u
/** How long a press has to be held to count as a long press. */
#define BOARD_KEY_LONG_MS 600u
/** Repeat period after a long press. */
#define BOARD_KEY_REPEAT_MS 200u
/**
 * How long after a release a second short press still counts as its partner.
 *
 * 300 ms is the conventional figure (Windows and macOS both default to 500 ms
 * for a mouse, but they are sampled at 125 Hz on a device that also has a
 * cursor; a wrist-sized UI wants a shorter one). It must stay **below
 * BOARD_KEY_LONG_MS**, and it is measured release-to-press rather than
 * press-to-press: the first release is the earliest moment at which "this was a
 * tap" is known, so it is the only timestamp available without delaying the tap.
 */
#define BOARD_KEY_DOUBLE_MS 300u

/** Reset the state machine. The pin configuration is done by CubeMX (the
    .ioc); no hardware initialisation happens here. */
void board_key_init(void);

/**
 * Scan once. **Call once per frame period**; dt_ms is the number of
 * milliseconds since the previous call.
 * @return the event that happened this frame, or BOARD_KEY_NONE
 */
board_key_event_t board_key_poll(uint32_t dt_ms);

/** Current debounced key state (true = held down). */
bool board_key_is_down(void);

/** How long the current press has lasted (milliseconds); when the key is not
    held it keeps the duration of the previous press. */
uint32_t board_key_hold_ms(void);

/** Total number of presses since power-up (for observation, and usable as a
    random seed). */
uint32_t board_key_presses(void);

/** Total number of double taps recognised since power-up (for observation).
    A uint16_t, so it wraps at 65 535: it is a counter for watching behaviour on
    the bench, not an identity, and the same reasoning that made
    `cgl_page_nav_t::reversals` a uint16_t applies here. */
uint32_t board_key_doubles(void);

/** Reset the state machine (for tests; not needed on the real target). */
void board_key_reset_state(void);

#endif /* BOARD_KEY_H */
