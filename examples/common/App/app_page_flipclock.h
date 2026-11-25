// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    app_page_flipclock.h
  * @brief   Split-flap (flip) clock page: six digits, each a card of two halves
  *          that turn 180 degrees about the digit's horizontal midline.
  *
  *  What the page is
  *  ----------------
  *  A digital wall clock drawn the way a mechanical flip clock works, with the
  *  framework's own integer trigonometry doing the projection:
  *
  *      +--------------------+  <- outer edge of the upper half-piece
  *      |    ##  ##  ##      |
  *      |   #        #       |   the UPPER PIECE turns +180 deg about the hinge:
  *      |   #        #       |     - its FRONT face carries the departing digit's
  *      +====================+  <-   top half and folds toward the hinge (visible
  *      |   #        #       |       while cos > 0)
  *      |   #        #       |     - its BACK face carries the arriving digit's
  *      |    ##  ##  ##      |       bottom half and lands *below* the hinge
  *      +--------------------+       (visible while cos < 0)
  *
  *      the LOWER PIECE is the same turn seen from the other side, i.e. the
  *      reverse: its FRONT face is the departing digit's bottom half (what the
  *      upper piece lands on) and its BACK face is the arriving digit's top half
  *      (what the upper piece uncovers, growing from the outer edge down).
  *
  *  Every digit position therefore has **four faces** -- two per half-piece -- and
  *  the two halves of the screen are always completely covered by them:
  *
  *      upper half, 0..90 deg : lower piece's BACK  (arriving top, uncovered)
  *                              + upper piece's FRONT (departing top, folding)
  *      lower half, 0..90 deg : lower piece's FRONT (departing bottom, in place)
  *      lower half, 90..180   : upper piece's BACK  (arriving bottom, landing)
  *                              over the departing bottom
  *      upper half, 90..180   : lower piece's BACK  (arriving top, fully exposed)
  *
  *  The turn itself is 30 fixed logic steps of `CGL_CFG_CLOCK_STEP_MS` (16 ms),
  *  i.e. 480 ms -- "about half a second", and **not one millisecond of it is
  *  wall-clock time**: the angle is a pure function of the step counter
  *  (`app_page_flipclock_turn_deg()`), so a dropped frame (an SPI band push, a
  *  covered page) can neither slow the flip down nor make it skip to the end.
  *  The angle is in **whole degrees** and the foreshortening is
  *  `cgl_cos_q8(CGL_ANGLE_DEG(deg))` -- the framework's own integer sine table
  *  (cgl_math.h), no libm and no floating point anywhere on this page.
  *
  *  One 180 degree turn, not two 90 degree flaps
  *  --------------------------------------------
  *  The card turns **180 degrees about the hinge in one motion**, and the two halves
  *  of the *display* are its two faces:
  *
  *      0..90 deg    the FRONT face is toward the viewer: the departing digit's top
  *                   half folds toward the hinge, foreshortened by cos, while what
  *                   it uncovers -- the arriving digit's top half -- grows from the
  *                   outer edge inward;
  *      90..180 deg  the BACK face has come round: the arriving digit's bottom half
  *                   lands from the hinge outward, over the departing one.
  *
  *  The two halves therefore move in *opposite* senses about the same axis (one
  * shrinks toward the hinge, the other grows away from it) and the back-face digits
  * appear exactly as the front ones go edge-on -- which is what "the back face is
  * gradually revealed" means, and why the turn cannot stop at 90 degrees. A two-flap
  * version (each half rotating 90 degrees, sequenced) draws the same picture out of
  * two cards and two timelines; one card with two faces is one angle, one cosine and
  * one progress counter, and it is what the reveal *requires*: past 90 degrees there
  * has to be something printed on the other side of the card.
  *
  *  The digits are the framework's dot matrix font, drawn through this page's own
  *  row sampler because the flip needs two things `cgl_font_draw_text()` cannot do:
  *  it magnifies each glyph pixel (`FLIP_SCALE` = 3, so a 12x24 cell becomes a
  *  36x72 card) and it draws a **half** of one at an arbitrary vertical scale,
  *  which is exactly the foreshortening `cos` above produces.
  *
  *  Switches (app_fx_config.h and the build)
  *  ----------------------------------------
  *      APP_FX_FLIPCLOCK   0 = the page is not part of this build at all: no page,
  *                             no menu row, no translation unit
  *                         1 = the page exists (the H563 demo builds it, the G431
  *                             one does not; see app_fx_config.h)
  *      FLIP_HOUR_MODE     FLIP_HOUR_24 (default) or FLIP_HOUR_12 -- 12 hour mode
  *                         maps 0 -> 12 and shows AM/PM next to it
  *      FLIP_ANIM_MS       the flip's duration in milliseconds, **quantised to the
  *                         fixed step** (a _Static_assert below keeps it exact)
  *      FLIP_COLON_BLINK   1 = the colon blinks at 1 Hz, 0 = steady
  *
  *  The time source, honestly stated
  *  --------------------------------
  *  Like the watch face page, this board has no RTC: the reading is `t0` (the
  *  power-on time below) advanced by the framework's own frame clock
  *  (`clk->now_ms - t0_ms`), which is exact, monotonic and keeps running while the
  *  page is covered. `app_page_flipclock_set_time()` is the RTC hook: one call
  *  re-anchors the clock and every digit that changes flips to its new value.
  ******************************************************************************
  */
#ifndef APP_PAGE_FLIPCLOCK_H
#define APP_PAGE_FLIPCLOCK_H

#include <cytgl/cgl_types.h>
#include <cytgl/cgl_page.h>
#include <cytgl/cgl_panel.h>
#include <cytgl/cgl_label.h>
#include <cytgl/cgl_anim.h>
#include <cytgl/cgl_screen.h>
#include <cytgl/cytgl_config.h>

#include "app_ctx.h"

/* -------------------------------------------------------------------------- */
/* Switches                                                                   */
/* -------------------------------------------------------------------------- */

/* --- the hour mode: one number, not two booleans ---------------------------
 *
 * WARNING: plain integers and not aliases of anything, for the same reason
 * app_page_clock.h spells its second-hand modes out: the *test suite* picks its
 * build with `#if FLIP_HOUR_MODE == FLIP_HOUR_12`, and the preprocessor reads an
 * unknown identifier as 0 -- an alias would make both modes compare equal.
 */
#define FLIP_HOUR_24 0 /**< 00..23 */
#define FLIP_HOUR_12 1 /**< 12, 1..11 with an AM/PM indicator */

/** Which of the two above the build shows. Override with -DFLIP_HOUR_MODE=... */
#ifndef FLIP_HOUR_MODE
#define FLIP_HOUR_MODE FLIP_HOUR_24
#endif

_Static_assert((FLIP_HOUR_MODE == FLIP_HOUR_24) || (FLIP_HOUR_MODE == FLIP_HOUR_12),
               "FLIP_HOUR_MODE must be FLIP_HOUR_24 or FLIP_HOUR_12");

/** 1 = the colon between HH:MM and MM:SS blinks once a second (on for the first
    half of every second), 0 = it is steady. */
#ifndef FLIP_COLON_BLINK
#define FLIP_COLON_BLINK 1
#endif

/* --- how long the turn takes, in **fixed steps** ---------------------------
 *
 * 480 ms, i.e. 30 steps of the framework's 16 ms logic step: the number a reader
 * wants ("about half a second") is what is written down, and the step count is
 * derived from it, not the other way round. The two _Static_asserts are what keep
 * "the animation lasts what the macro says" true: a mesh of the duration that is
 * not a whole number of steps would leave the last step a fraction short, and the
 * flip would end on a visible sliver instead of landing.
 */
#define FLIP_ANIM_MS 480u
#define FLIP_STEPS ((uint8_t)(FLIP_ANIM_MS / CGL_CFG_CLOCK_STEP_MS))

_Static_assert((FLIP_ANIM_MS % CGL_CFG_CLOCK_STEP_MS) == 0u,
               "FLIP_ANIM_MS must be a whole number of CGL_CFG_CLOCK_STEP_MS steps");
_Static_assert(FLIP_STEPS >= 2u, "a flip needs at least two steps to be a flip");

/** The turn's easing curve. IN_OUT_QUAD is "slow at both ends, quick in the
    middle", which is what a spring-driven flap actually does; LINEAR reads as a
    robot, and IN_QUAD (a gravity fall) lands with a jolt. */
#ifndef FLIP_EASE
#define FLIP_EASE CGL_EASE_IN_OUT_QUAD
#endif

/* -------------------------------------------------------------------------- */
/* The digit face -- which glyph source this build draws with                */
/* -------------------------------------------------------------------------- */

/*
 * A flip clock's digits are the one thing on this page a reader looks at, and the
 * one thing a magnified text font cannot do well. The framework's `cgl_font_12x24`
 * is a **12x24** dot matrix (a 12 px em), so drawing it at 36x72 means repeating
 * every glyph row three times: measured on the panel, a '0' had **9 distinct rows**
 * in its 72 and its edges stepped in three-pixel stairs. Rasterising the same font
 * **at the size it is displayed** gives 21..35 distinct rows for the same area.
 *
 * `FLIP_FACE` picks which source the page uses. Both are the same painter, the same
 * geometry macros and the same tests -- a face is a `flip_digit_face_t` (below), so
 * adding a third one is a generated header plus three lines here.
 *
 *      FLIP_FACE_ASCII12  the framework's own 12x24 font, magnified 3x. No flash at
 *                         all, and the look this page shipped with first: kept
 *                         because a build that cannot afford 2.5 KB still works, and
 *                         because it is the honest A/B for the one below.
 *      FLIP_FACE_BOLD40   DejaVu Sans Bold rasterised **at 40x50** (the size it is
 *                         displayed at, 1:1) by `tools/mkfont.py --digits`, ink
 *                         cropped so the digit fills the cell and the hinge cuts it
 *                         in half. 10 glyphs x 250 B = **2.5 KB of flash**, no RAM.
 */
#define FLIP_FACE_ASCII12 0
#define FLIP_FACE_BOLD40 1

/** Which face this build draws. Default: the native one (see the note above). */
#ifndef FLIP_FACE
#define FLIP_FACE FLIP_FACE_BOLD40
#endif

#if FLIP_FACE == FLIP_FACE_BOLD40
#include "flip_digits_bold40.h" /* generated: tools/mkfont.py --digits 40x50 */
#define FLIP_FACE_W FLIP_DIGITS_BOLD40_W
#define FLIP_FACE_H FLIP_DIGITS_BOLD40_H
#define FLIP_FACE_BPR FLIP_DIGITS_BOLD40_ROW_BYTES
#define FLIP_FACE_SCALE 1
#define FLIP_FACE_STRIDE ((uint16_t)(FLIP_FACE_BPR * FLIP_FACE_H))
#define FLIP_FACE_FIRST 0u
/* WARNING: the table by its **own** name, not through a macro of the same name as
   the header's include guard -- `FLIP_DIGITS_BOLD40` is the guard, and it expands to
   nothing, which turned the assignment into a syntax error. The macros the header
   exports are the `_W / _H / _ROW_BYTES / _INK_*` ones. */
#define FLIP_FACE_DATA flip_digits_bold40

/* The generated cell is the digits' ink plus one pixel: the ink is centred, so the
   cell's middle row -- the flip's hinge -- is the middle of the digit. */
_Static_assert(FLIP_DIGITS_BOLD40_INK_Y0 == (FLIP_DIGITS_BOLD40_H - 1 - FLIP_DIGITS_BOLD40_INK_Y1),
               "the digit face's ink must be centred vertically or the hinge cuts it unevenly");
_Static_assert(((FLIP_DIGITS_BOLD40_H % 2) == 0),
               "the digit face's cell must have an even height: the hinge is its middle row");
_Static_assert((FLIP_DIGITS_BOLD40_INK_X0 == (FLIP_DIGITS_BOLD40_W - 1 - FLIP_DIGITS_BOLD40_INK_X1)),
               "the digit face's ink must be centred horizontally");

#elif FLIP_FACE == FLIP_FACE_ASCII12
#include <cytgl/cgl_font.h>
/* The framework's ASCII font, read as a digit face. WARNING: the numbers here must
   be the font's own; `on_create` checks them at run time and `flipclock_host_test`
   asserts them, because that font is a runtime object and not a macro. */
#define FLIP_FACE_W 12
#define FLIP_FACE_H 24
#define FLIP_FACE_BPR 2
#define FLIP_FACE_SCALE 3
#define FLIP_FACE_STRIDE 48u
#define FLIP_FACE_FIRST ((uint16_t)('0' - 0x20u))
#define FLIP_FACE_DATA (cgl_font_12x24.data)

#else
#error "FLIP_FACE must be FLIP_FACE_ASCII12 or FLIP_FACE_BOLD40"
#endif

/* -------------------------------------------------------------------------- */
/* Geometry -- public, because the host test asserts the layout              */
/* -------------------------------------------------------------------------- */

/** The glyph cell as it lands on the panel: the face's cell times its magnification
    (1 for a natively rasterised face, 3 for the framework's 12x24). */
#define FLIP_GLYPH_W (FLIP_FACE_W * FLIP_FACE_SCALE)
#define FLIP_GLYPH_H (FLIP_FACE_H * FLIP_FACE_SCALE)

/** The padding the card leaves around the ink. The vertical padding sits at the
    **outer** edge of each half (the hinge side has none): the digit's two halves meet
    at the hinge, so any padding there would split the digit in the middle. */
#define FLIP_PAD_X 2
#define FLIP_PAD_Y 3

/** The card: the glyph plus the padding, split into two halves by the hinge. */
#define FLIP_CARD_W (FLIP_GLYPH_W + (2 * FLIP_PAD_X))
#define FLIP_HALF_H ((FLIP_GLYPH_H / 2) + FLIP_PAD_Y)
#define FLIP_CARD_GAP 2
#define FLIP_CARD_H ((2 * FLIP_HALF_H) + FLIP_CARD_GAP)

/** Within a pair (HH, MM, SS) and around a colon. The gaps are tighter than they
    were for the 36 px glyph, which is what pays for the wider native digit. */
#define FLIP_DIGIT_GAP 3
#define FLIP_COLON_W 13
#define FLIP_COLON_GAP 3
#define FLIP_COLON_PITCH (FLIP_COLON_GAP + FLIP_COLON_W + FLIP_COLON_GAP)

/** The colon's dots: square, and as thick as the digit's stems (11 px at 40x50). */
#define FLIP_DOT 7

/** The six digits: HH:MM:SS. */
#define FLIP_DIGITS 6u

/** The whole time block, and where it sits: centred horizontally, with the header
    above it and the hint line below. */
#define FLIP_TOTAL_W \
    ((FLIP_DIGITS * FLIP_CARD_W) + (3 * FLIP_DIGIT_GAP) + (2 * FLIP_COLON_PITCH))
#define FLIP_X0 ((int16_t)((CGL_CFG_SCREEN_W - FLIP_TOTAL_W) / 2))
/** A little above centre: the header line goes above the block and the hint below. */
#define FLIP_Y0_BIAS 6
#define FLIP_Y0 ((int16_t)(((CGL_CFG_SCREEN_H - FLIP_CARD_H) / 2) - FLIP_Y0_BIAS))

_Static_assert(FLIP_TOTAL_W <= CGL_CFG_SCREEN_W, "the six digits do not fit the panel width");
_Static_assert((FLIP_GLYPH_H % 2) == 0, "the glyph must have an even height: the hinge is its middle");
_Static_assert((FLIP_CARD_H + (2 * FLIP_Y0_BIAS)) < CGL_CFG_SCREEN_H,
               "the card block plus the header and hint lines do not fit the panel height");

/**
 * One digit face: where the ten glyphs are and how big they are.
 *
 * `scale` is the *display* magnification, and it is what makes the framework's own
 * font usable here: a face is either rasterised at the size it is displayed (scale 1,
 * every destination row its own source row) or magnified (scale 3, three destination
 * rows per source row). The painter handles both with one accumulator, and the
 * area-average resample below only has work to do when the flip foreshortens the face.
 */
typedef struct
{
    const uint8_t *data; /**< glyphs 0..9, row major, `bpr` bytes per row, bit 0 = left */
    uint8_t bpr;         /**< bytes per row of the cell                              */
    uint8_t w;           /**< the cell's width, in source pixels                     */
    uint8_t h;           /**< the cell's height, in source pixels (even)             */
    uint8_t scale;       /**< display magnification: 1 = native, 3 = the 12x24 font  */
    uint16_t stride;     /**< bytes per glyph                                        */
    uint16_t first;      /**< the table index of '0'                                 */
} flip_digit_face_t;

/** The face this build draws (`FLIP_FACE` above).
 *
 * WARNING: returned **by value** rather than as a static: the ASCII face's glyph
 * table is `cgl_font_12x24.data`, a field of a runtime object, so it is not a
 * constant expression and cannot initialise a static. Five small fields, copied once
 * per painted face and inlined away -- and the two faces stay one code path. */
CGL_AINLINE flip_digit_face_t flip__face(void)
{
    flip_digit_face_t f;

    f.data = (const uint8_t *)FLIP_FACE_DATA;
    f.bpr = (uint8_t)FLIP_FACE_BPR;
    f.w = (uint8_t)FLIP_FACE_W;
    f.h = (uint8_t)FLIP_FACE_H;
    f.scale = (uint8_t)FLIP_FACE_SCALE;
    f.stride = (uint16_t)FLIP_FACE_STRIDE;
    f.first = (uint16_t)FLIP_FACE_FIRST;
    return f;
}

/** Which half of a digit a face carries. */
#define FLIP_HALF_TOP 0u
#define FLIP_HALF_BOTTOM 1u

/** The two colons, in order. */
#define FLIP_COLONS 2u

/** Power-on wall time: 10:09:00, the pose every watch is photographed at -- and
    the same reading the watch face page starts from, so the two pages of this demo
    agree about what time it is.

    Power-on, **not first entry**: the anchor is the frame clock's own origin, so the
    reading is `FLIP_START + uptime` and this page may be destroyed and rebuilt (which
    is what the navigator does on every exit) without moving it. See the warning on
    the time base below. */
#ifndef FLIP_START_H
#define FLIP_START_H 10u
#endif
#ifndef FLIP_START_M
#define FLIP_START_M 9u
#endif
#ifndef FLIP_START_S
#define FLIP_START_S 0u
#endif

/** Colon c sits between digit cells (2c + 1) and (2c + 2). */
CGL_AINLINE uint8_t flip__colon_after(uint8_t colon)
{
    return (uint8_t)((2u * colon) + 1u);
}

/** Screen x of digit cell `i`, in **page** coordinates (the widget's frame is the
    whole screen, so they are also widget-relative). */
CGL_AINLINE int16_t flip__cell_x(uint8_t i)
{
    int16_t x = FLIP_X0;
    uint8_t k;

    for (k = 0u; k < i; k++)
    {
        /* Every odd cell ends a pair, so a colon block follows it. */
        x = (int16_t)(x + FLIP_CARD_W + (((k & 1u) != 0u) ? FLIP_COLON_PITCH : FLIP_DIGIT_GAP));
    }
    return x;
}

/** Screen x of colon `c` (the *cell*: the dots start FLIP_COLON_GAP further in). */
CGL_AINLINE int16_t flip__colon_x(uint8_t c)
{
    return (int16_t)(flip__cell_x(flip__colon_after(c)) + FLIP_CARD_W);
}

/** Screen y of one half's box. */
CGL_AINLINE int16_t flip__half_y(uint8_t half)
{
    return (int16_t)((half == FLIP_HALF_TOP) ? FLIP_Y0 : (FLIP_Y0 + FLIP_HALF_H + FLIP_CARD_GAP));
}

/**
 * One digit position.
 *
 * `from` is what the two front faces carry (what is on screen), `to` what the two
 * back faces carry (what is arriving). While `turning` the display is a blend of
 * the two -- see the file header for which face covers which -- and when `turn`
 * reaches `FLIP_STEPS` the card has landed and the two are made equal, which is
 * invisible because the last animated frame and the resting frame are the same
 * picture (`turn_deg(FLIP_STEPS - 1) == 180` exactly, which the host test asserts).
 */
typedef struct
{
    uint8_t from;    /**< the digit on the front faces (0..9)               */
    uint8_t to;      /**< the digit on the back faces (0..9)                */
    uint8_t turn;    /**< 0..FLIP_STEPS-1 while turning, FLIP_STEPS when done */
    bool turning;
} flip_digit_t;

/**
 * The page. All static storage: it is a member of `app_ui_t` (see app_ui.c), so
 * there is no heap and no allocation anywhere on this page.
 */
struct app_page_flipclock
{
    cgl_page_t base; /**< <- must be the first member */

    app_links_t *links;   /**< cross-page links, from ctx->app */
    cgl_screen_t *screen; /**< borrowed: the frame clock and the FPS readout */

    /* --- the time base -----------------------------------------------------
     * `t0` anchored at `t0_ms`; the reading is `t0 + (clk->now_ms - t0_ms)`, so it
     * is derived from the global frame clock rather than accumulated, and it keeps
     * running while the page is covered.
     *
     * WARNING: `t0_ms` is **0** -- the frame clock's own origin, which is power-on --
     * and never the page's first frame. The navigator **destroys** the page it pops
     * (`nav__finish()` -> `nav__detach_destroy()`), so leaving this page and coming
     * back runs `on_create()` again: an anchor measured from the first frame after
     * that would restart the reading at `FLIP_START_*` on every re-entry, with the
     * time the user spent elsewhere simply lost. `0` is also exactly what
     * `cgl_watch_init()` gives the watch face (`t0_ms = 0`), which is what keeps the
     * two clock pages of this demo telling the same time.
     * -------------------------------------------------------------------- */
    uint32_t t0_ms;
    uint32_t last_ms; /**< `clk->now_ms` as of the last frame: the reading is
                           `t0 + (last_ms - t0_ms)`, answerable at any time */
    uint8_t t0_h;
    uint8_t t0_m;
    uint8_t t0_s;

    /** A time parked by `app_page_flipclock_set_time()`: applied at the top of the
        next frame, because a `clk->now_ms` only exists inside `on_frame` -- the same
        idiom as the watch face. It re-anchors, so it is the one thing that *does*
        move the reading to "now". */
    bool set_pending;
    uint8_t set_h;
    uint8_t set_m;
    uint8_t set_s;

    /** Replay the whole display as a flip on the next frame (page entry). */
    bool replay;

    /* --- the six digit positions ------------------------------------------ */
    flip_digit_t digit[FLIP_DIGITS];

    /** The turn step each cell was last **damaged** at. One byte per digit, and it
        is what keeps a resting page from repainting six cards 60 times a second:
        the damage is reported when a turn step *changes*, not while it runs. */
    uint8_t drawn[FLIP_DIGITS];

    /** The colon's blink phase as last drawn, so the damage is reported when it
        *changes* rather than every frame. */
    bool colon_on;

    /** AM/PM as last written into the mode label (12 hour mode only). */
    bool pm;

    /* --- widgets ----------------------------------------------------------- */
    cgl_widget_t root;   /**< the wall: a vertical gradient plus a glow behind the digits */
    cgl_widget_t cards;  /**< the six cards and the two colons */
    cgl_label_t title;   /**< "FLIP CLOCK"                                             */
    cgl_label_t mode;    /**< "24H" or "12H AM"                                        */
    cgl_label_t hint;    /**< the key hint, like every other page's                   */

    /* --- readouts a test or the menu may ask for --------------------------- */
    uint32_t frames;
    uint32_t steps;
};

/** The only declaration of the name `app_page_flipclock_t`, here. */
typedef struct app_page_flipclock app_page_flipclock_t;

/**
 * Create the page (registration only; the widget tree is built in `on_create`).
 * See `cgl_page_ctx_t` and the note at the top of app_ctx.h.
 */
void app_page_flipclock_attach(cgl_page_t *page, const cgl_page_ctx_t *ctx);

/**
 * Re-anchor the clock at a wall time: from the next frame on, the display shows
 * `h:m:s` advancing from that instant, and every digit whose value changes flips
 * to it. This is the RTC hook.
 *
 * The request is parked and applied at the top of the next frame (where the frame
 * clock -- the anchor instant -- is actually available), so calling it before the
 * first frame is legal and exact.
 */
void app_page_flipclock_set_time(app_page_flipclock_t *p, uint8_t h, uint8_t m, uint8_t s);

/**
 * Turn all six digits over once, from the reading they show now to the reading one
 * second later -- the page's entrance (and its short press), and the only way to
 * see six flips at once without waiting for 23:59:59.
 */
void app_page_flipclock_flip_all(app_page_flipclock_t *p);

/** The time the display is showing right now, as seconds since midnight. */
uint32_t app_page_flipclock_seconds_of_day(const app_page_flipclock_t *p);

/* --- pure functions, so that a test can state the animation instead of
       photographing it ------------------------------------------------------ */

/**
 * The flip's eased progress after `step` steps, Q8 (0..256).
 *
 * `step` is clamped to `0..FLIP_STEPS - 1`, and the last step maps to **exactly**
 * 256 because the progress is stretched over `FLIP_STEPS - 1` intervals: a turn
 * that fell a fraction short of a quarter of a turn would end on a sliver of the
 * old digit, which is a visible one-pixel seam on the panel and invisible in this
 * function's absence.
 */
uint16_t app_page_flipclock_turn_q8(uint8_t step);

/** The same progress as the rotation angle in **whole degrees**, 0..180. */
uint8_t app_page_flipclock_turn_deg(uint8_t step);

/**
 * The foreshortening of the fold at `step`, Q8: `cgl_cos_q8(CGL_ANGLE_DEG(deg))`,
 * i.e. +256 at the start, 0 edge-on and -256 when the card has landed. Positive is
 * "the front faces are toward the viewer" (the first half of the turn), negative
 * "the back faces are" -- which is the whole of the two-face model.
 */
int16_t app_page_flipclock_turn_cos(uint8_t step);

/** The card box of one digit cell, in screen coordinates. */
cgl_rect_t app_page_flipclock_cell_rect(uint8_t cell);

/** The box of one half of a digit cell, in screen coordinates. */
cgl_rect_t app_page_flipclock_half_rect(uint8_t cell, uint8_t half);

/** The colon's box (its two dots are inside it, FLIP_COLON_GAP from the edges). */
cgl_rect_t app_page_flipclock_colon_rect(uint8_t colon);

/** The digit a cell is showing: the arriving one while it is turning, else the
    one at rest. This is what a test (or the menu) should read. */
uint8_t app_page_flipclock_digit_at(const app_page_flipclock_t *p, uint8_t cell);

/** The digit a cell is turning *to* (equal to `digit_at` at rest). */
uint8_t app_page_flipclock_digit_arriving(const app_page_flipclock_t *p, uint8_t cell);

/** The step a cell's turn is at, `FLIP_STEPS` at rest. */
uint8_t app_page_flipclock_turn_step(const app_page_flipclock_t *p, uint8_t cell);

/** Is this cell turning right now? */
bool app_page_flipclock_turning(const app_page_flipclock_t *p, uint8_t cell);

/**
 * The 24 hour hour mapped to what a 12 hour display shows: 0 -> 12, 13 -> 1, and
 * so on. Pure, and public, because "0 is 12 AM" is the one conversion a 12 hour
 * clock gets wrong; the table is a page of this file and not a caller's business.
 */
uint8_t app_page_flipclock_hour12(uint8_t h);

/** The reading the display is showing, without the ms (valid after the first
    frame; before it, the configured start reading). */
void app_page_flipclock_now(const app_page_flipclock_t *p, uint8_t *h, uint8_t *m, uint8_t *s);

/** Frame callbacks this page received (does not grow while the page is covered). */
uint32_t app_page_flipclock_frames(const app_page_flipclock_t *p);

/** Logical steps this page received. */
uint32_t app_page_flipclock_steps(const app_page_flipclock_t *p);

#endif /* APP_PAGE_FLIPCLOCK_H */
