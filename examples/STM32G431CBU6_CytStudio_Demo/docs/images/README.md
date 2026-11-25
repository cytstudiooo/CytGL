# img/ -- real frames rendered on the PC

These are not design mockups: they are the result of **the real UI framework code** rendering on a PC (the same `src/` + `App/` sources,
with only "SPI pushing to the ST7789" replaced by "writing into a memory array").

How they are generated (no development board needed): configure the PC test build, build it, then
run the snapshot tests that write these frames into `build/`:

```bash
cmake -B build/host -DCYTGL_BUILD_TESTS=ON
cmake --build build/host
ctest --test-dir build/host -R "render|bar" --output-on-failure
```

`render_test` writes the 26 `frame00..25` snapshots (page transitions and the Genie "suck-in"),
`bar_test` writes the built-in bar widget's gallery; both land in `build/` as `.ppm` and `.bmp`. This
directory holds snapshot copies of a few of those frames (renamed to `01..07`), which is handy for
referencing from the documentation and for people who do not have gcc installed.

## GIFs (`gifs/`)

`gifs/` holds seven animated GIFs of the same PC-rendered UI, one take per effect. They come from a
different program than the stills: `tests/anim_frames.c` records **every** frame of a scene at the
firmware cadence (16 ms), and `tools/ppm2gif.py` packs the frames into one GIF. One command rebuilds
all seven, which takes well under a minute and needs nothing but the host toolchain and Pillow:

```powershell
tools/make_gifs.ps1                 # -> docs/images/gifs/*.gif
tools/make_gifs.ps1 -Scenes clock -KeepFrames -Scale 2
```

| File | Recorded frames | Scene | What it shows |
|---|---|---|---|
| `menu.gif` | 88 | `menu` | the highlight bar sliding over the four items, driven by real key events (the bar is a 140 ms tween) |
| `trans.gif` | 108 | `trans` | the transition gallery: `S_IN`/`S_OUT` (the watch), `GENIE_IN`/`GENIE_OUT` (the smash page) and `COVER_UP` (the info overlay) |
| `clock.gif` | 184 | `clock` | the entrance reveal (the hands sweep up from 12:00, the chapter ring fills) and then the ticking second hand with its comet trail |
| `flip.gif` | 306 | `flip` | the split-flap clock: all six cards turning on entry, then one digit a second, the `:09 -> :10` rollover and a whole-display flip on a short press |
| `smash.gif` | 190 | `smash` | one full round: the heavy ball inbound, the impact, the scatter, the settle and the self-rebuild |
| `bullet.gif` | 89 | `bullet` | bullet time: inbound, impact, the freeze ramp and the first 90° of the orbit around debris that is not moving |
| `overlay.gif` | 75 | `overlay` | the info page as a translucent overlay (alpha 190): the dot matrix below keeps being drawn -- and stays frozen -- through it |

Every GIF loops, and each frame directory also gets a `scene.txt` with the frame count, the
per-frame delay and the chapter marks ("frame 44 is where `GENIE_IN` starts"), so a reader can tie
any moment in the animation back to the code. `-KeepFrames` keeps those frame directories. The
frame count above is what was recorded at 16 ms per frame; the GIF itself stores fewer, longer
frames, because the encoder merges consecutive identical frames (a held screen is time passing, not
information) -- the total playing time is unchanged, so a tick that holds still really does hold.

> Playing a milestone snapshot set as a GIF is a slideshow, not an animation: the recorder exists
> because a GIF is the frames *in between*. That is why these are recorded rather than assembled from
> the `01..07` stills above, and why the encoder can also be pointed at `build/frame*.ppm` from
> `render_test` (its transitions become a GIF the same way, though with visible cuts where the test
> skips ahead).

> **One of the seven is not in *this* board's firmware.** `flip.gif` records the split-flap clock
> page, and the G431 demo leaves that page out (`APP_FX_FLIPCLOCK 0` in its `CytGL.rproj`: it costs
> 7.6 KB of flash and 568 B of RAM, so the H563 demo is the one that builds it). The recorder is a
> PC program with every page compiled in, so it records the page whatever the board's build contains:
> the GIF documents what the page looks like, not what this board boots into. See
> `../../../../common/App/app_fx_config.h` for the switch and the measured numbers.
>
> The same thing is visible in `menu.gif` and `trans.gif`: they were recorded before the page
> existed, so they show the **four**-row menu this board really boots into, while a fresh
> `tools/make_gifs.ps1` would record five rows (the recorder's menu contains every page this build
> has). Those two are deliberately left as they are.

## The two animations in the UI

| Element | Colour | Notes |
|---|---|---|
| Dot-matrix logo | cream `#EEE8D5` | the `CytStudio` assembled from 480 physics balls, rebuilt after the heavy ball smashes it apart |
| Heavy ball | amber `#FFB020` | flies in from off the left edge, ploughs through the dot matrix, and triggers a delayed rebuild after leaving the screen (cycle ~2.6 s) |
| Bounce ball | red `#FF0000` | falls under gravity across **the whole viewport**, bounces off all four walls, passes through the dot matrix and knocks away the dots in its way |

> Both animation widgets have **exactly the same frame** (both are screen y 19..152).
> The bounce ball's active area is the whole viewport (ball centre screen y 22..151), so it passes through the dot matrix
> and knocks away the dots in its way -- a deliberately kept interaction.

Four readouts in the bottom bar: `FPS` frame rate, `DOTS` number of live dots, `SMASH` logo rebuild rounds, `B` cumulative bounce count of the bounce ball.

## Snapshots

| File | tick | Time | Picture | Bottom-bar readouts |
|---|---|---|---|---|
| `01-clean-logo.png` | 10 | 0.17 s | the dot matrix is intact, the heavy ball is still off screen, the bounce ball has just been launched | `FPS 0` `DOTS 480` `SMASH 0` `B 1` |
| `02-ball-entering.png` | 60 | 1.02 s | the heavy ball cuts in, the bounce ball is in the middle | `FPS 58` `DOTS 476` `SMASH 0` `B 2` |
| `03-smash-spread.png` | 90 | 1.53 s | large-scale scatter; the bounce ball is below at y=78 | `FPS 58` `DOTS 471` `SMASH 0` `B 3` |
| `04-settle-aftermath.png` | 120 | 2.04 s | the aftermath, debris scattered | `FPS 58` `DOTS 433` `SMASH 0` `B 4` |
| `05-second-cycle.png` | 200 | 3.40 s | the second SMASH round is in progress | `FPS 58` `DOTS 480` `SMASH 1` `B 6` |
| `06-bar-widget-gallery.png` | `bar_test` output | the built-in `cgl_bar` widget in every shape the test asserts on | four horizontal bars (plain 65%, signed range `-50..50`, border + 4 segments, reversed) and five vertical level meters at 0/25/50/75/100% |
| `07-bounce-ball.png` | 10 | 0.17 s | how the bounce ball looks right after launch (same as `01`) | `B 1` |

> The `FPS` in the table is the clock reading under the PC-side mock driver; it does not represent the frame rate on the board.
> The numeric changes can be cross-checked with `build/logo_test.exe` (pure logo physics) and `build/bounce_test.exe`
> (bounce-ball physics); neither needs hardware.

Related documents:

- [`../../../../README.md`](../../../../README.md) -- project overview and quick start
- [`../application.md`](../application.md) -- the smash animation, the bounce ball, physics and pseudo-3D
- [`../hardware.md`](../hardware.md) -- this board: pinout, SPI/DMA, panel orientation
- the CytGL manual (chapter 3) -- the layers and the life cycle of one frame
- the CytGL manual (chapter 18) -- the PC test suite and the snapshot tooling
