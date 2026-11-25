// SPDX-License-Identifier: Apache-2.0
// Copyright (C) 2026 CytStudio <cyte_studio@foxmail.com>
/**
  ******************************************************************************
  * @file    cgl_icon.h
  * @brief   LCD UI framework - tintable 1-bit icon.
  *
  *  Why a *mask* and not a bitmap
  *  -----------------------------
  *  The framework has no image assets and no place to put them: a 320x172 RGB565
  *  screen is 110 KB and the reference MCU has 32 KB of RAM for everything. An
  *  icon therefore cannot be a colour bitmap. It is a **1-bit mask**: one bit per
  *  pixel, so a 16x16 glyph costs 32 bytes of flash, and the colour comes from the
  *  widget (`fg`), which is what makes one asset usable for a white icon on a dark
  *  header and a grey one on a disabled row.
  *
  *  The storage convention is **the font's**, deliberately and exactly
  *  (cgl_font.h):
  *
  *      byte index = row * bytes_per_row + (column / 8)
  *      bit  index = column % 8          (bit 0 is the left-most pixel)
  *
  *  Two reasons for not inventing a second layout: the same baker (`tools/`) and
  *  the same reader can serve both, and a project that already has an 8x8 glyph
  *  table can use it as icons without converting anything. `cgl_icon_mask_t` is
  *  the asset; it is POD, has no lifetime, and normally lives in flash as
  *  `static const`.
  *
  *  Integer scaling, and no interpolation
  *  -------------------------------------
  *  `scale` is a whole number of pixels per mask pixel. There is no smooth
  *  resampling: a screen-space blur of a 1-bit mask would have to invent grey
  *  levels that the asset does not contain, and the framework's answer to "soft
  *  edges" is the geometry-based `cgl_blur` family, not a resampler. The cost of a
  *  scaled icon is one filled square per **set** bit, so an icon's price is
  *  proportional to its ink -- a mostly-empty glyph at scale 8 is cheap, a solid
  *  one is not, and `CGL_CFG_ICON_MAX_SCALE` closes the range.
  *
  *  The widget is `CGL_WF_CLIP`-capable like every other one: `draw` paints its
  *  whole frame with `bg` first (the framework never clears a background for a
  *  widget, see the CytGL manual, section 16.1), so the frame is exactly the
  *  widget's bounding box and nothing outside it is touched.
  *
  *  Drawing one somewhere else
  *  --------------------------
  *  `cgl_icon_draw_mask()` is the rasteriser on its own. It is public because
  *  `cgl_list` draws a mask in a row it owns rather than owning one
  *  `cgl_icon_t` per row (a list of 200 items must not need 200 widgets), and
  *  because a widget with its own layout should not have to re-derive the bit
  *  order. It mirrors `cgl_canvas_pixel_blend_q8()`, exposed for the same reason.
  ******************************************************************************
  */
#ifndef CGL_ICON_H
#define CGL_ICON_H

#include <cytgl/cgl_widget.h>
#include <cytgl/cgl_label.h> /* cgl_align_t: where the glyph sits in the frame */
#include <cytgl/cytgl_config.h>

/**
 * A 1-bit icon mask. **POD with no lifetime**: it holds a pointer to a static
 * table and nothing else, so it can live in flash, be shared by any number of
 * widgets, and be copied by value.
 */
typedef struct
{
    uint8_t width;       /**< mask width in pixels                                  */
    uint8_t height;      /**< mask height in pixels                                 */
    uint8_t bytes;       /**< == ((width + 7) / 8) * height; a `_Static_assert` style
                              consistency check lives in the tests, not here      */
    const uint8_t *data; /**< `bytes` bytes, row major, bit 0 = left-most pixel     */
} cgl_icon_mask_t;

typedef struct cgl_icon cgl_icon_t;

struct cgl_icon
{
    cgl_widget_t base; /**< <- must be first, see the CytGL manual, section 16.1 */

    const cgl_icon_mask_t *mask; /**< NULL = draw nothing (the frame is still cleared) */
    cgl_color_t fg;              /**< colour the set bits are painted in               */
    cgl_color_t bg;              /**< self-clearing background of the whole frame      */

    uint8_t scale;    /**< whole pixels per mask pixel, 1..CGL_CFG_ICON_MAX_SCALE */
    uint8_t align;    /**< cgl_align_t: where the glyph sits **horizontally**      */
    uint8_t disabled; /**< 1 = the glyph fades towards `bg`                        */
};

/* -------------------------------------------------------------------------- */
/* the rasteriser, on its own                                                 */
/* -------------------------------------------------------------------------- */

/**
 * Paint `mask` with its **top-left corner at (x, y)**, each mask pixel becoming a
 * `scale` x `scale` square of `color`. Every argument is used literally: no
 * alignment, no clearing, no clipping beyond the canvas's own window (the walker
 * installs the owning widget's frame as the clip before `draw`, so a caller that
 * needs the glyph confined has to have set that up, exactly as `draw` would).
 *
 * A NULL mask, a zero `scale`, a NULL data pointer or a mask with no bits is a
 * silent no-op -- this is a primitive, not a widget, and a widget is where
 * refusals get counted (`cgl_icon_set_scale()`).
 *
 * It goes through `cgl_canvas_fill_rect()`, so pan, warp, clip, source window and
 * group opacity all apply without this function knowing they exist.
 */
void cgl_icon_draw_mask(cgl_canvas_t *c, const cgl_icon_mask_t *mask, int16_t x, int16_t y,
                        uint8_t scale, cgl_color_t color);

/** Scaled height of a mask, 0 for a NULL mask. Handy for centring a row. */
int16_t cgl_icon_mask_h(const cgl_icon_mask_t *mask, uint8_t scale);

/** Scaled width of a mask, 0 for a NULL mask. */
int16_t cgl_icon_mask_w(const cgl_icon_mask_t *mask, uint8_t scale);

/* -------------------------------------------------------------------------- */
/* the widget                                                                 */
/* -------------------------------------------------------------------------- */

/** Create an icon: no mask (draws only its background), `fg`/`bg`, scale 1, `CGL_ALIGN_CENTER`, enabled. */
void cgl_icon_init(cgl_icon_t *ic, const char *name, cgl_rect_t frame,
                   cgl_color_t fg, cgl_color_t bg);

/** Attach/detach the mask (NULL = nothing to draw, but the frame is still cleared). Repaints only when it changed. */
void cgl_icon_set_mask(cgl_icon_t *ic, const cgl_icon_mask_t *mask);

/** Replace `fg` / `bg`. Repaints only when one really changed. */
void cgl_icon_set_colors(cgl_icon_t *ic, cgl_color_t fg, cgl_color_t bg);

/**
 * Set the whole-pixel upscale.
 *
 * `scale` 0 or above `CGL_CFG_ICON_MAX_SCALE` is **refused** (the previous value
 * stands) and counted in `cgl_icon_rejected()`; the setter has no "modified"
 * return, so the counter is how a caller finds out -- and it is also the number a
 * host test asserts on. Setting the value it already has is a no-op.
 */
void cgl_icon_set_scale(cgl_icon_t *ic, uint8_t scale);

/** The current upscale (a fresh icon is 1). */
uint8_t cgl_icon_get_scale(const cgl_icon_t *ic);

/** Where the glyph sits horizontally inside the frame (it is always vertically centred). */
void cgl_icon_set_align(cgl_icon_t *ic, cgl_align_t align);

/** Dim the glyph: `fg` fades a third of the way into `bg`, matching cgl_button / cgl_toggle. Repaints when it changed. */
void cgl_icon_set_disabled(cgl_icon_t *ic, bool disabled);

bool cgl_icon_is_disabled(const cgl_icon_t *ic);

/** Cumulative refused `cgl_icon_set_scale()` calls (out of `1..CGL_CFG_ICON_MAX_SCALE`); normally 0. */
uint32_t cgl_icon_rejected(void);

#endif /* CGL_ICON_H */
