# traders-decomp

Static recompilation of **Traders: The Intergalactic Trading Game** (1992,
Linel; DOS), built with the [pcrecomp](https://github.com/sp00nznet/pcrecomp) toolbox. The game's
16-bit x86 is lifted to C and run on pcrecomp's `recomp16` DOS runtime and
SDL2. No emulator is involved.

pcrecomp is a git submodule (`vendor/pcrecomp`), used by the lift tools:
clone with `git clone --recursive`, or run `git submodule update --init` in
an existing checkout. (`PCRECOMP_HOME` points the tools at another checkout;
without either they fall back to a sibling `../pcrecomp`.)

Game files are not in this repo. Unzip your copy into `original/`:

```
original/Traders/T.EXE  (+ *.PP, *.CMF, GERMAN.TXT, SHOWFILM.EXE, FXDRIVER.EXE)
```

## What's in the box

| File | What it is |
|------|------------|
| `T.EXE` | The game. Turbo C++ 1.0 (1990), 16-bit DOS MZ, unpacked. 43 code segments, DGROUP at `29D2`. **The recompilation target.** |
| `SHOWFILM.EXE` | Intro film player that T.EXE EXECs. Hand-written asm, EXEPACK'd; unpack it to `work/unpacked/` (below). **Lifted too**, as `sf_XXXXX`. |
| `FXDRIVER.EXE` | Linel's resident CMF music driver (Borland C++ 1991), `INT 64h`. LZEXE 0.91 with the `LZ91` signature stripped; unpack it to `work/unpacked/` (below). **Lifted too**, as `fx_XXXXX`. |
| `*.PP` | PowerPacker 2.0 compressed graphics (an Amiga port). The game unpacks them itself. |
| `*.CMF` | Creative Music Files (AdLib/OPL2 music). |

## Pipeline

```bash
# 1. function catalog: pcrecomp analyze.py + largemodel16, and Ghidra's list
#    as a second opinion (work/ghidra/T.EXE_functions.txt, see below)
python3 tools/analyze_traders.py

# 2. lift every function to C (src/recomp/gen/)
python3 tools/lift_traders.py

# 2b. the music driver: unpack (LZEXE, signature restored), catalog, lift (src/recomp/gen_fx/)
python3 -c "d=bytearray(open('original/Traders/FXDRIVER.EXE','rb').read()); d[0x1c:0x20]=b'LZ91'; open('work/fxd_lz91.exe','wb').write(d)"
python3 vendor/pcrecomp/tools/drm/unlzexe.py work/fxd_lz91.exe work/unpacked/FXDRIVER.EXE
python3 tools/analyze_traders.py fx
TRAD_TARGET=fx python3 tools/lift_traders.py

# 2c. the intro film: unpack (EXEPACK) and lift (src/recomp/gen_sf/); its
#     routines are listed by hand in the script (hand-written asm, 1.6 KB)
python3 vendor/pcrecomp/tools/drm/unexepack.py original/Traders/SHOWFILM.EXE work/unpacked/SHOWFILM.EXE
python3 tools/lift_showfilm.py

# 3. build and run (from the repo root)
cmake -B build && cmake --build build -j
./build/traders            # optional args as TRADERS.BAT passes them: VGA EGA TANDY BEEPER
```

Ghidra (headless) produced the reference catalog and a full pseudo-C
decompile in `work/ghidra/` (`T.EXE_decompiled.c`), useful for reading:

```bash
analyzeHeadless work/ghidra traders -import original/Traders/T.EXE -overwrite \
  -scriptPath vendor/pcrecomp/tools/ghidra \
  -postScript ExportFunctions.java $PWD/work/ghidra -postScript DecompileAll.java $PWD/work/ghidra
```

Ghidra loads the image at `1000:0000`, so Ghidra `SSSS:OOOO` = image offset
`SSSS*16+OOOO-0x10000`. Lifted functions are named `fn_XXXXX` by **image
offset** (file offset − 0x3600).

### Options

The backtick key (`` ` ``) opens an Options panel over the game, which stops
while it is open. Up and Down choose a line, Return (or Space, Left, Right)
changes it, and `` ` `` or Esc closes it. Changes are saved at once in
`work/options.cfg` (`TRAD_OPTIONS=path` for another file).

| Option | Effect |
|--------|--------|
| Skip intro film | on by default: the game goes straight to its title, as if the film had run (as the Pocket core's Core Setting does). Turned off, the film plays from the next start |
| Alternate Keys | in play (not in the menus): RIGHT KEYS fire with Space or Right Shift as well as Ins; LEFT KEYS move with W A S D instead of Q Z A X and fire with J or Left Shift instead of Space. Choose the sets in the game's Control Menu as usual |
| Mute sound when paused | silence while the game is paused (P). The original keeps playing the music through a pause; with this on it carries on silently and is heard again from where it has got to |
| Show game paused | while the game is paused (P), the picture goes dark grey with GAME PAUSED in the middle, in the main menu's heading font; it clears on unpause |

### Debug switches

| Variable | Effect |
|----------|--------|
| `TRAD_HEADLESS=1` | no window |
| `TRAD_WATCHDOG=N` | exit after N s, writing `work/screen.bmp` and the dispatch misses |
| `TRAD_VERBOSE=1` | log mode sets and file opens |
| `TRAD_PORTLOG=1` | log each distinct port write |
| `TRAD_TRACE=1` | log dispatches |
| `TRAD_KEYS="4000:Return,5000:F1"` | scripted keys (SDL key names) at ms |
| `TRAD_SHOTS="6000:work/a.bmp"` | screenshots at ms (`tools/shots.sh` tiles them into a PNG); with a window, also `work/a.win.bmp`, the window as drawn |
| `TRAD_SQUARE=1` | square pixels (16:10); by default the 320x200 picture fills a 4:3 area as on a VGA monitor, each pixel 1.2x as tall as wide (enlarged 5x6 with sharp edges, then scaled to the window) |
| `TRAD_WAV=work/a.wav` | record the audio (16-bit mono, 49,716 Hz) |
| `TRAD_MUTE=1` | no audio device |
| `TRAD_KEYLOG=work/k.txt` | log every OPL key-on (channel, F-number, block, ms) |
| `TRAD_VECLOG=1` | log get/set of the INT 8 and 1Ch vectors |
| `TRAD_NOFX=1` | don't load FXDRIVER (no music in AdLib mode) |
| `TRAD_NOFILM=1` | skip the intro film (the game's EXEC of SHOWFILM fails, as it did before the film was lifted) |
| `cmake -B build-check -DTRAD_NATIVE_CHECK=ON` | every call to a native routine also runs its lifted body on a copy of the machine; prints `[native-check]` mismatches |
| `TRAD_SPCHECK=1 python3 tools/lift_traders.py` + `cmake -B build-sp -DTRAD_SPCHECK=ON` | per-call SP/BP audit, call histogram, live call stack at the watchdog |

## Status

**Playable, with sound.** See [docs/BRINGUP.md](docs/BRINGUP.md). T.EXE lifts
to 1,144 functions and FXDRIVER.EXE (the music driver) to 145, both with 0
failures. They run together the way TRADERS.BAT runs them: FXDRIVER goes
resident on `INT 64h` first, then the game. Music plays on an emulated AdLib
(OPL2, `src/host/opl2.c`), along with the game's own AdLib sound effects.
With the `BEEPER` option, music and effects play on
an emulated PC speaker. Keyboard only (the game has no mouse support). The
trading screens' sign is repainted from the German "PREIS" to "PRICE" as
its picture is unpacked (`crt_native.c`; the original's English release
showed PREIS). The intro film plays: T.EXE EXECs SHOWFILM.EXE, whose lift (19 routines) runs
as the child process in EGA mode 0Dh, then the game carries on.

## Analogue Pocket

The same lift runs on the Pocket as an openFPGA core:
[traders-pocket](https://github.com/bertrandom/traders-pocket)
(a RISC-V SoC in the FPGA, from the SkyRoads core). Its firmware compiles
`src/recomp`, `src/host/dos_host.c`, `vga.c` and `crt_native.c` from here
unchanged, with its own front end in place of `main.c` and `audio.c`.

## Layout

```
tools/analyze_traders.py   catalog -> work/functions.json, work/ghidra_funcs.json
tools/lift_traders.py      lift driver (adapted from DinoPark's lift_full.py)
tools/lift_showfilm.py     lift of SHOWFILM.EXE, its routines listed by hand
src/host/dos_host.c        the machine, shared with the Pocket firmware: loader, PSP/env, ports, interrupts, FXDRIVER resident,
                           EXEC of SHOWFILM (the intro)
src/host/screen.h          which menu is running (g_screen), kept by the SCREENS wrappers lift_traders.py puts around the menu loops
src/host/main.c            desktop front end (SDL): window, keys, audio device, scripted input, screenshots, watchdog
src/host/options.c         desktop: the Options panel (` key), drawn over the game in its own fonts, kept in work/options.cfg
src/host/gamefont.c        the game's fonts from FONTS.PP (a PP20 unpacker and a glyph drawer), shared with the Pocket firmware
src/host/vga.c             planar VGA (Mode X): planes, latches, CRTC start address; EGA mode 0Dh for the film
src/host/crt_native.c      routines run natively: Borland CRT (_setargv, 32-bit divide) and, for speed, the game's
                           PP decrunch, huge memcpy and chunky-to-planar (checked: -DTRAD_NATIVE_CHECK=ON)
tools/native_check/        the lifted bodies of those, to check the native ones against
src/host/opl2.c            YM3812 (AdLib) emulator, written for this project
src/host/audio.c           AdLib + PC speaker ports, SDL output, WAV recording
src/recomp/                pcrecomp runtime/recomp16, vendored, with Traders changes
src/recomp/gen/            lifted T.EXE (generated, never committed)
src/recomp/gen_fx/         lifted FXDRIVER.EXE (generated, never committed)
src/recomp/gen_sf/         lifted SHOWFILM.EXE (generated, never committed)
work/                      analysis output, Ghidra project, logs (never committed)
vendor/pcrecomp/           the pcrecomp toolkit (submodule): analyzer, lifter, unpackers, Ghidra scripts
tools/pcrecomp_home.py     where the tools find it (PCRECOMP_HOME, the submodule, ../pcrecomp)
```

Lifted output and game files are derivative of the original and stay out of
git; run `python3 vendor/pcrecomp/tools/audit_repo.py .` before publishing.
