# SegaSonic The Hedgehog on the Wii

Sega's 1993 arcade trackball game running as a native Wii program. It is built from cheviman's decompilation, not an emulator.

It runs at full speed on real hardware: 4.8 ms a frame on average and 9.4 ms at worst, when a frame lasts 16.7 ms. Not one frame was late in a test of 14,400.

**There is no game data here.** You need your own ROM set (MAME's `sonic`).

## Porting it to something else? Start here

This is the order to read things in, for a person or an AI agent:

1. `docs/32X_PORTING_NOTES.txt`: what the game asks of its hardware, with measurements, and a plan for the Sega 32X. Sections 13 and 14 cover how this version got fast and what carries over. Section 15 is feedback on a video of a 32X port.
2. `src/s32_scene.cpp`: how each frame becomes a short list of rectangles. It has no Wii code in it.
3. `patches/`: what a big-endian processor needs. The 32X's SH-2 is big-endian too.
4. [cheviman/segasonic-decomp](https://github.com/cheviman/segasonic-decomp): the game itself, as readable C.

## Where things are

| File | What it does |
|---|---|
| `src/main_sonic.cpp` | The Wii program: start-up, controls, timing, log |
| `src/s32_scene.cpp`, `.h` | Turns the System 32's layers and sprites into a list of rectangles, back to front. No Wii code in it, so it is the file to read for other ports |
| `src/gx_sonic.cpp`, `.h` | Draws that list with the Wii's graphics chip |
| `src/sound_chips.c`, `src/ym3438.c` | cheviman's sound chips, changed to make many samples per call |
| `src/wii_audio.cpp` | Sends the sound to the Wii's audio hardware |
| `src/mem2_c.cpp` | Puts big allocations in the Wii's larger memory |
| `src/astropad.h`, `src/home.h`, `src/bootdol.h` | An arcade USB pad, finding the data folder, going back to a launcher |
| `patches/` | The big-endian changes to segasonic-port 1.5.0 |
| `docs/32X_PORTING_NOTES.txt` | Measurements of the game and advice for a Sega 32X version |

The game itself is not in this repository. `setup.sh` fetches it from [cheviman/segasonic-port](https://github.com/cheviman/segasonic-port).

## Build

You need devkitPPC with libogc and libfat (devkitPro's `wii-dev` group), plus git.

```sh
git clone https://github.com/nullpixel-dev/SegaSonic-Wii
cd SegaSonic-Wii
sh setup.sh
make
```

`setup.sh` may warn that `refs/tags/v1.5.0` is not a commit. That is harmless.

The result is `build/boot.dol`.

## Run

1. Make `segasonic.assets` from your own ROM set: run segasonic-port on a computer once with your `sonic.zip`, and it writes the file. Do not share it.
2. Put it on your SD card or USB stick as `cps2/segasonic.assets`. The folder is called `cps2` because this port shares it with our other games.
3. Put `boot.dol` on the same card or stick as `apps/segasonic/boot.dol`, and start it from the Homebrew Channel.

It writes `cps2/segasonic.log`, with timing every 300 frames. Settings and scores are kept in `cps2/segasonic.nv`.

### Controls (up to three players)

| | Classic Controller | GameCube |
|---|---|---|
| Roll | D-pad or stick | D-pad or stick |
| Jump | A, B, X or Y | A, B, X or Y |
| Start | PLUS | START |
| Coin | MINUS | Z |
| Leave | HOME | L + R + START |

## How it got fast

The first version drew every pixel in software, as the arcade board does. It took 21.9 ms a frame. These are the changes that mattered:

1. **Rectangles, not pixels.** One for each visible tile and one for each sprite, in the board's own layer order.
2. **Blank tiles are found once at the start** and never drawn.
3. **Window edges are merged** across lines, so most layers are cut into a few rectangles, not 224 lines.
4. **Each sprite is unpacked once and kept.** The key leaves out the palette, so a new colour costs nothing.
5. **Only palettes that changed are sent.**
6. **The FM chips make up to 64 samples per call,** one voice at a time.

The full story, with numbers, is in sections 13 and 14 of `docs/32X_PORTING_NOTES.txt`.

## The big-endian patch

The decompiled game keeps its memory in the V60's little-endian order and reads it through typed pointers. The patch makes that work on a big-endian processor:

* GCC's `scalar_storage_order("little-endian")` goes on every struct that maps the game's or sound board's RAM.
* Small little-endian types (`runtime/include/s32/le.h`) are used for the 16 and 32-bit tables. Their roughly 750 uses were changed by a script.
* The test hashes read words as little-endian bytes, so results can be compared between machines.

A big-endian build of the patched source gave the same state, picture and sound as the PC build over 900 frames of attract mode, and in a scripted run that starts a game. It needs GCC, because Clang does not have that attribute. The patch is meant to change nothing on a little-endian machine.

## Known limits

* Only the arcade game is here, not segasonic-port's console version with its menus and time attack.
* If two blended layers sit above a third and disagree about whether it shows through, only the first is followed. It comes up now and then. We have not seen it look wrong.
* Screens turned upside down by the board's flip setting are not drawn properly.
* `segasonic.log` has a field called `odd`. Anything but 0 means the game asked for something the renderer does not fully support. Search for `odd |=` in `src/s32_scene.cpp` to see what each bit stands for.

## Credits and licences

* **cheviman (Sebastian Toyos)**: the decompilation, segasonic-port, and the sound chip code that `src/sound_chips.c` and `src/ym3438.c` come from. BSD-3-Clause, see `LICENSES/`.
* **MAME** (BSD-3-Clause): System 32 video by Aaron Giles, which segasonic-port's video and our `s32_scene.cpp` follow.
* **ymfm** by Aaron Giles (BSD-3-Clause): the YM3438's behaviour and tables.
* **devkitPro**: devkitPPC, libogc and libfat.

The patch and those two sound files are BSD-3-Clause. Everything else in `src/` is GPL-3.0-only, see `LICENSE`. Put together with AI help.

SegaSonic The Hedgehog belongs to SEGA. This project is not connected with or endorsed by SEGA.
