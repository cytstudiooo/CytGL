// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_image.h
  * @brief   LCD UI framework - flash-resident image assets, a band-bound
  *          rasteriser, and the two widgets that use them.
  *
  *  Why a module at all, and why it is not "an icon with more colours"
  *  ---------------------------------------------------------------------
  *  `cgl_icon` is deliberately a **1-bit mask**: a 16x16 glyph costs 32 bytes of
  *  flash and takes its colour from the widget. That is the right answer for a
  *  toolbar icon and the wrong answer for a picture, so this module sits beside
  *  it rather than inside it. The two do share one thing on purpose: the **bit
  *  order** of `CGL_IMG_MASK1` is `cgl_icon`'s, byte for byte, so one baker
  *  (`tools/mkbmp.py`) and one reader serve both and an existing 1-bit table can
  *  be wrapped as an image without converting anything.
  *
  *  Everything lives in flash, nothing is decoded into RAM
  *  -------------------------------------------------------
  *  A 320x172 RGB565 screen is 110 KB; the reference MCU has 32 KB of RAM for
  *  everything, and its build currently sits at `bss 32720 / 32768` -- 48 bytes
  *  free. So an image cannot be "loaded": a `cgl_img_t` is a **POD descriptor
  *  with no lifetime** pointing at a `static const` table, and the rasteriser
  *  turns one source pixel into one store (or one blend) at a time. An asset the
  *  application never names is not linked at all -- `libcytgl.a` pulls
  *  `cgl_image.o` in only when something references a `cgl_image_*` symbol, and
  *  `--gc-sections` then drops the rest, exactly like `cgl_label.c` or
  *  `cgl_button.c`. That is why this module has **no `CGL_CFG_IMAGE` switch**:
  *  the link already does the job, and a switch would only create a second way to
  *  say the same thing (see `CGL_CFG_ARC` in cytgl_config.h for when one is
  *  warranted -- a module big enough that its *tables* dominate).
  *
  *  The four formats, and why there are four
  *  --------------------------------------
  *  They are not four spellings of one thing. Each has a genuinely different
  *  inner loop, which is why `fmt` is an enum and not a `bpp` field:
  *
  *      RGB565   store the pixel; skip it when it equals `key`
  *      COV8     blend(dst, ink, cov); skip when cov == 0
  *      PAL8     store palette[index]; skip index `key`
  *      MASK1    store `ink` where the bit is set; skip where it is clear
  *
  *  `COV8` is the one that earns its place on a microcontroller. It turns a
  *  greyscale drawing into an **8-bit coverage mask plus one ink colour supplied
  *  at run time by the widget**, so a single baked table serves a white sprite on
  *  black, an amber sprite on dark, or a dimmed sprite in a disabled row. That is
  *  what `cgl_icon` does with one bit per pixel -- except that `COV8` keeps the
  *  antialiased edges a 1-bit mask has to throw away. A white-line-on-black
  *  drawing is exactly this shape, and it is 6400 bytes per 80x80 frame against
  *  12800 for the same art in RGB565.
  *
  *  Transparency: a colour key, not an alpha channel
  *  -------------------------------------------------
  *  A per-pixel alpha would double the size of every `RGB565`/`PAL8` asset and
  *  add a multiply to the hot loop. The alternative every 1980s LCD controller
  *  used is to name **one** value that means "leave the destination alone", and
  *  it costs **zero bytes per pixel** -- one flag and one word in the
  *  descriptor. That is `has_key` / `key`, and it is the whole transparency
  *  story for the two opaque formats. `COV8` and `MASK1` do not need it: their
  *  absence of ink *is* their transparency.
  *
  *  Integer scaling, and no resampling
  *  ----------------------------------
  *  `scale` is a whole number of pixels per source pixel, capped by
  *  `CGL_CFG_IMAGE_MAX_SCALE`. There is no interpolation: resampling a bitmap
  *  would have to invent intermediate colours the asset does not contain, and the
  *  framework's answer to soft edges is the geometry-based `cgl_blur` family, not
  *  a resampler. The same rule as `cgl_icon`, and the cost is the same shape --
  *  one filled block per source pixel, so a mostly-empty sprite at scale 4 is
  *  cheap and a solid one is not.
  *
  *  Consequence worth stating plainly: **bake at the displayed size**. An 80x80
  *  source shown at 40x40 is four times smaller as `COV8` than baked at native
  *  resolution, and `tools/mkbmp.py --scale 2` is the lever. The firmware will
  *  not do it for you, and deliberately so.
  *
  *  The band binding is not an optimisation
  *  ----------------------------------------
  *  A widget is painted once per band -- four rows of a 320x172 panel, so 43
  *  times for one picture -- and every band redraws the tree from the root. A
  *  rasteriser that walks its own image box in every band therefore pays 43
  *  times for the same shape, which for an 80-row image is 3440 row visits to
  *  draw 80 rows. `cgl_image_draw()` binds the walk to
  *  `cgl_canvas_src_window()`: the band itself while the canvas is flat, the
  *  band's **pre-image** while a warp is installed. Removing that clamp is not a
  *  micro-optimisation -- it is the difference between one pass and 43 on a page
  *  transition. This is the same bound `cgl_arc` uses, and for the same reason.
  *
  *  `cgl_image_draw()` is public for the reason `cgl_icon_draw_mask()` is: a
  *  widget with its own layout (a list row, a page drawing a picture behind its
  *  own text) should not have to re-derive the coordinate system, and the
  *  primitives that do so must not be able to disagree about it.
  ******************************************************************************
  */
#ifndef CGL_IMAGE_H
#define CGL_IMAGE_H

#include <cytgl/cgl_types.h>
#include <cytgl/cgl_canvas.h>
#include <cytgl/cgl_widget.h>
#include <cytgl/cgl_label.h> /* cgl_align_t: where the picture sits in the frame */
#include <cytgl/cytgl_config.h>

/**
 * Pixel storage. The value is a byte in `cgl_img_t::fmt` and is validated on
 * entry; anything else makes `cgl_image_draw()` a no-op rather than a wild read.
 */
typedef enum
{
    /** 2 B/px, the panel's own format. A direct store; nothing to decode. */
    CGL_IMG_RGB565 = 0,
    /**
     * 1 B/px **coverage** (0 = draw nothing, 255 = draw `ink` entirely) plus one
     * ink colour that the caller supplies at draw time. The antialiased,
     * re-tintable sprite: `cgl_icon`'s idea with the soft edges kept.
     */
    CGL_IMG_COV8 = 1,
    /** 1 B/px palette index + up to 256 RGB565 entries. Flat-colour artwork. */
    CGL_IMG_PAL8 = 2,
    /**
     * 1 bit/px, **the font's bit order** (cgl_font.h), byte for byte the same as
     * `cgl_icon_mask_t`:
     *
     *      byte index = row * ((w + 7) / 8) + (column / 8)
     *      bit  index = column % 8          (bit 0 is the left-most pixel)
     *
     * Eight times smaller than `COV8` and hard edged -- it is the format to reach
     * for when flash is the binding constraint and a staircase along a diagonal
     * is not.
     */
    CGL_IMG_MASK1 = 3
} cgl_img_fmt_t;

/**
 * An image asset. **POD with no lifetime**: it holds pointers to static tables
 * and nothing else, so it can live in flash, be shared by any number of widgets,
 * and be copied by value. `tools/mkbmp.py` writes one of these out for you.
 */
typedef struct
{
    uint16_t w;     /**< visible width in pixels                                    */
    uint16_t h;     /**< visible height in pixels                                   */
    /**
     * **Pixels per row in `data`**, which is `w` for a whole image and something
     * larger for a sub-rectangle view.
     *
     * This field exists because of a trap that is easy to walk into and produces a
     * picture that looks *almost* right: a view of cells 2..13 of a 14-cell strip
     * is 12 cells wide, but the table rows are still 14 cells wide. Indexing a
     * row by `w` shears the image by one cell per row -- which on a 80 px sprite
     * is a diagonal smear that reads as "the asset is wrong" rather than as "the
     * stride is wrong". `cgl_img_sub()` fills it in, and the tests assert it
     * row by row rather than only on the first one.
     */
    uint16_t stride;
    uint16_t bytes; /**< size of `data`; a consistency check the tests assert on, not
                         a value the rasteriser ever reads (see the note on
                         `cgl_icon_mask_t::bytes`)                                   */
    uint8_t fmt;    /**< cgl_img_fmt_t                                                 */
    uint8_t n_pal;  /**< `PAL8`: entries actually used in `pal`; 0 for every other
                         format. Present so a caller can tell "2 colours" from
                         "a palette of 2 out of 256" without counting                */
    uint8_t has_key;/**< 1 = `key` is a real transparency rule; 0 = nothing is
                         skipped. For `PAL8` it is a **palette index**; for
                         `RGB565` it is a colour. Meaningless for `COV8` / `MASK1`,
                         which carry their own absence-of-ink                      */
    uint8_t reserved; /**< keeps `key` on a 4-byte boundary so both pointer members
                          stay word aligned; documented rather than implicit, for the
                          reason in cgl_widget.h's `alpha_q8` note                */
    uint16_t key;   /**< the value compared against, meaningful when `has_key`      */
    const uint8_t *data;      /**< the pixels, row major, `stride` apart        */
    const cgl_color_t *pal;   /**< `PAL8` only; NULL otherwise                     */
} cgl_img_t;

/* -------------------------------------------------------------------------- */
/* geometry                                                                    */
/* -------------------------------------------------------------------------- */

/** Scaled width, 0 for a NULL image or a zero scale. Handy for centring a row. */
int16_t cgl_img_w(const cgl_img_t *img, uint8_t scale);

/** Scaled height, 0 for a NULL image or a zero scale. */
int16_t cgl_img_h(const cgl_img_t *img, uint8_t scale);

/**
 * A **view** onto a rectangle of `src`, written into `out`. No pixels are copied
 * and nothing is allocated: `out` shares `src`'s `data` pointer with an offset,
 * which is what makes "one atlas, N frames" cost one descriptor instead of N.
 *
 * This is how an animation strip is built: bake a horizontal strip (or a CxR
 * grid) once, then ask for cell `k`.
 *
 * @return false -- and count it in `cgl_image_rejected()` -- when `src` is NULL,
 *         `out` is NULL, the rectangle is empty, or it reaches outside `src`.
 *         A rectangle that only *partly* fits is **clamped** and accepted: a cell
 *         that runs off the end of a strip is a normal authoring mistake, and
 *         silently reading past the table is not an option.
 */
bool cgl_img_sub(const cgl_img_t *src, cgl_rect_t r, cgl_img_t *out);

/* -------------------------------------------------------------------------- */
/* the rasteriser, on its own                                                  */
/* -------------------------------------------------------------------------- */

/**
 * Paint `img` with its **top-left corner at (x, y)**, each source pixel becoming
 * a `scale` x `scale` block. Coordinates are **primitive** coordinates, so pan,
 * warp, clip and src_clip all apply without this function knowing they exist.
 *
 * @param ink the colour `COV8` and `MASK1` are painted with. **Ignored** by
 *            `RGB565` and `PAL8`, which carry their own colour.
 *
 * A NULL image, a NULL data pointer, a zero `w`/`h`, an unknown `fmt` or a zero
 * `scale` is a **silent no-op** -- this is a primitive, not a widget, and a
 * widget is where refusals get counted (`cgl_image_set_scale()`). A `COV8` pixel
 * whose coverage is 0, a `MASK1` bit that is clear and a pixel equal to `key`
 * are the same kind of nothing: they leave the destination exactly as it was.
 *
 * Cost is proportional to the **drawn** area, not the image's: the row walk is
 * bound to `cgl_canvas_src_window()`, so an 80-row image in a 4-row band visits
 * 4 rows.
 */
void cgl_image_draw(cgl_canvas_t *c, const cgl_img_t *img, int16_t x, int16_t y,
                    uint8_t scale, cgl_color_t ink);

/* -------------------------------------------------------------------------- */
/* the widget                                                                  */
/* -------------------------------------------------------------------------- */

typedef struct cgl_image cgl_image_t;

/**
 * A still picture.
 *
 * As every other widget in the framework, `draw` paints its **whole frame** with
 * `bg` first (the framework never clears a background for a widget, see the
 * CytGL manual section 16.1), so the frame is this widget's exact bounding box
 * and nothing outside it is touched. That matters here more than for most: a
 * widget with `CGL_WF_CLIP` **physically cannot** draw outside its frame (the
 * walker installs the frame as the clip before calling `draw`), so a picture
 * larger than its frame is not "clipped", it is **missing**. `cgl_image_fit()`
 * below exists to make that impossible to get wrong by hand.
 */
struct cgl_image
{
    cgl_widget_t base; /**< <- must be first, see the CytGL manual, section 16.1 */

    const cgl_img_t *img; /**< NULL = draw nothing (the frame is still cleared) */
    cgl_color_t ink;      /**< what `COV8` / `MASK1` pixels are painted in        */
    cgl_color_t bg;       /**< self-clearing background of the whole frame         */

    uint8_t scale;    /**< whole pixels per source pixel, 1..CGL_CFG_IMAGE_MAX_SCALE */
    uint8_t align;    /**< cgl_align_t: where the picture sits **horizontally**     */
    uint8_t disabled; /**< 1 = the ink fades towards `bg`                          */
};

/** Create: no asset (draws only its background), `ink`/`bg`, scale 1, centred, enabled. */
void cgl_image_init(cgl_image_t *im, const char *name, cgl_rect_t frame,
                    cgl_color_t ink, cgl_color_t bg);

/** Attach/detach the asset (NULL = nothing to draw, the frame is still cleared). Repaints only when it changed. */
void cgl_image_set_img(cgl_image_t *im, const cgl_img_t *img);

/** Replace `ink` / `bg`. Repaints only when one really changed. */
void cgl_image_set_colors(cgl_image_t *im, cgl_color_t ink, cgl_color_t bg);

/**
 * Set the whole-pixel upscale.
 *
 * 0, or above `CGL_CFG_IMAGE_MAX_SCALE`, is **refused** (the previous value
 * stands) and counted in `cgl_image_rejected()`; a caller asking for 0 wants
 * "invisible", which is `cgl_widget_set_visible()`, and silently turning that
 * into 1 would make a typo look like a feature. Setting the value it already has
 * is a no-op.
 */
void cgl_image_set_scale(cgl_image_t *im, uint8_t scale);

/** The current upscale (a fresh image widget is 1). */
uint8_t cgl_image_get_scale(const cgl_image_t *im);

/** Where the picture sits horizontally inside the frame (always vertically centred). */
void cgl_image_set_align(cgl_image_t *im, cgl_align_t align);

/** Dim the picture: `ink` fades a third of the way into `bg`, the same mix cgl_button / cgl_toggle / cgl_icon use. */
void cgl_image_set_disabled(cgl_image_t *im, bool disabled);

bool cgl_image_is_disabled(const cgl_image_t *im);

/**
 * Resize the frame so the asset fits it exactly at the current scale, keeping
 * the centre where it was.
 *
 * It is here because the `CGL_WF_CLIP` rule above makes "the frame must be as big
 * as the picture" a **correctness** requirement rather than a style one, and
 * because the arithmetic (centre-preserving growth/shrink in whole pixels) is the
 * kind of thing that should be asked for once and asserted once.
 */
void cgl_image_fit(cgl_image_t *im);

/**
 * Cumulative refused calls: `cgl_image_set_scale()` outside 1..MAX, and
 * `cgl_img_sub()` with an empty or unreachable rectangle. Normally 0.
 */
uint32_t cgl_image_rejected(void);

/* -------------------------------------------------------------------------- */
/* the sprite: one asset, a sequence of frames                                 */
/* -------------------------------------------------------------------------- */

typedef struct cgl_sprite cgl_sprite_t;

/**
 * A frame-sequence player over one image holding N equally sized cells.
 *
 * "An animated sprite" is the first thing a UI wants that a single asset cannot
 * express, and the naive fix -- N `cgl_image_t` widgets and a page that swaps
 * their assets each frame -- costs N descriptors **and** invalidates the whole
 * frame every time the index changes. This widget holds **one pointer** and one
 * `uint16_t` index instead, and derives the cell rectangle in `draw`.
 *
 * The bake is one strip or grid (`tools/mkbmp.py --strip` / `--atlas CxR`); the
 * cell size is the only thing a caller has to state, and the frame count is
 * **derived** from it (`sheet->w / cell_w` columns by `sheet->h / cell_h` rows),
 * so it cannot disagree with the asset.
 *
 * It uses a plain millisecond accumulator rather than a `cgl_anim_t`: a frame
 * clock has no easing curve to express, and the tween is 24 bytes of RAM this
 * widget would spend to compute `elapsed >= frame_ms`.
 */
struct cgl_sprite
{
    cgl_widget_t base; /**< <- must be first, see the CytGL manual, section 16.1 */

    const cgl_img_t *sheet; /**< the strip or grid; NULL = background only     */
    cgl_color_t ink;        /**< what `COV8` / `MASK1` cells are painted in     */
    cgl_color_t bg;         /**< self-clearing background of the whole frame    */

    uint32_t acc_ms;   /**< time banked towards the next frame                */
    uint16_t cell_w;   /**< cell width in source pixels                      */
    uint16_t cell_h;   /**< cell height in source pixels                     */
    uint16_t frame;    /**< current frame index, 0..frames-1                 */
    uint16_t frame_ms; /**< milliseconds per frame; 0 = "as fast as a frame"  */

    uint8_t scale;    /**< whole pixels per source pixel                     */
    uint8_t align;    /**< cgl_align_t: where the cell sits horizontally      */
    uint8_t playing;  /**< 1 = `update` advances the index                    */
    uint8_t pingpong; /**< 1 = play 0..n-1..0 instead of wrapping            */

    /**
     * Which way the ping-pong is going (`+1` / `-1`). **Only meaningful while
     * `pingpong` is 1**, and reset to `+1` whenever the mode or the frame is set.
     *
     * It is an explicit byte rather than something folded into `frame`, because
     * the saving is one byte of RAM on a widget that is only worth having on a
     * board with hundreds of kilobytes to spare, and the price of folding it in is
     * an accumulator that has to be walked backwards -- code that is correct the
     * day it is written and on no later day.
     */
    int8_t dir;
};

/** Create: no sheet (draws only its background), `ink`/`bg`, scale 1, centred, stopped at frame 0. */
void cgl_sprite_init(cgl_sprite_t *sp, const char *name, cgl_rect_t frame,
                     cgl_color_t ink, cgl_color_t bg);

/**
 * Attach a sheet and state the cell size. `cell_w`/`cell_h` are in **source**
 * pixels; `scale` then multiplies them.
 *
 * A cell size that does not divide the sheet, or that leaves zero frames, is
 * **refused** (the previous sheet stands) and counted in
 * `cgl_sprite_rejected()`. Clamping instead would be worse: a strip of 14 frames
 * asked for cells of 90 px would silently become 1 frame, and the animation would
 * look like a working page that does not move.
 */
void cgl_sprite_set_sheet(cgl_sprite_t *sp, const cgl_img_t *sheet,
                         uint16_t cell_w, uint16_t cell_h);

/** Current frame count, derived from the sheet and cell size; 0 with no sheet. */
uint16_t cgl_sprite_frames(const cgl_sprite_t *sp);

/** The rectangle cell `index` occupies in the sheet's own coordinates. */
cgl_rect_t cgl_sprite_cell(const cgl_sprite_t *sp, uint16_t index);

/** Jump to `index` (clamped into range). Repaints only when it really changed. */
void cgl_sprite_set_frame(cgl_sprite_t *sp, uint16_t index);

/** The current frame index; 0 with no sheet. */
uint16_t cgl_sprite_get_frame(const cgl_sprite_t *sp);

/** Set the dwell time per frame in milliseconds. 0 means "advance once per `update`". */
void cgl_sprite_set_frame_ms(cgl_sprite_t *sp, uint16_t ms);

/** Start/stop advancing. Repaints only when it changed (a stop does not repaint: nothing moved). */
void cgl_sprite_set_playing(cgl_sprite_t *sp, bool playing);

bool cgl_sprite_is_playing(const cgl_sprite_t *sp);

/** 0 = wrap from the last frame back to the first; 1 = run to the end and back. */
void cgl_sprite_set_pingpong(cgl_sprite_t *sp, bool pingpong);

/** Replace `ink` / `bg`. Repaints only when one really changed. */
void cgl_sprite_set_colors(cgl_sprite_t *sp, cgl_color_t ink, cgl_color_t bg);

/** Same integer-upscale rules as `cgl_image_set_scale()`, refused values counted in `cgl_sprite_rejected()`. */
void cgl_sprite_set_scale(cgl_sprite_t *sp, uint8_t scale);

/** Where the cell sits horizontally inside the frame (always vertically centred). */
void cgl_sprite_set_align(cgl_sprite_t *sp, cgl_align_t align);

/** Resize the frame to the cell at the current scale, keeping the centre. See `cgl_image_fit()`. */
void cgl_sprite_fit(cgl_sprite_t *sp);

/** Cumulative refused calls (see `cgl_sprite_set_sheet()` / `cgl_sprite_set_scale()`). Normally 0. */
uint32_t cgl_sprite_rejected(void);

#endif /* CGL_IMAGE_H */