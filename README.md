# traders-decomp

Static recompilation of **Traders: The Intergalactic Trading Game** (1992,
Linel; DOS), built with the [pcrecomp](https://github.com/sp00nznet/pcrecomp) toolbox. The game's
16-bit x86 is lifted to C and run on pcrecomp's `recomp16` DOS runtime and
SDL2. No emulator is involved.

pcrecomp is a git submodule (`vendor/pcrecomp`), used by the lift tools:
clone with `git clone --recursive`, or run `git submodule update --init` in
an existing checkout. (`PCRECOMP_HOME` points the tools at another checkout;
without either they fall back to a sibling `../pcrecomp`.)

### Game files

Game files are not in this repo. The decomp is built against the release of
Traders preserved on the Internet Archive:
[Traders - The Intergalactic Trading Game (1992)](https://archive.org/details/msdos_Traders_-_The_Intergalactic_Trading_Game_1992).
Other releases may differ: the lift addresses functions by image offset, so
a different `T.EXE` will not line up.

Download the ZIP from that page and unzip it into `original/` at the repo
root, so that the game's folder lands at `original/Traders/` (if your unzip
puts the files directly in `original/`, move them into `original/Traders/`):

```
original/Traders/T.EXE  (+ *.PP, *.CMF, GERMAN.TXT, SHOWFILM.EXE, FXDRIVER.EXE, TRADERS.BAT)
```

The build lifts the three executables, so check that yours match:

| File | Size | MD5 | SHA-1 |
|------|-----:|-----|-------|
| `T.EXE` | 208,160 | `85b0ceba06ae85529253a5acc9a86557` | `bc64f523fcc479873edcb7f672dca94ad669b1bf` |
| `FXDRIVER.EXE` | 13,046 | `80b8dd101b8721d459e379b19fccd55d` | `b163b83b1064690d6ea9b111608ffe12b2eac07c` |
| `SHOWFILM.EXE` | 68,331 | `3875cbdfa5795dbfaae39be7a3826ff1` | `09b5730894ebc78adc1212a6699076e030260ae8` |

```bash
cd original/Traders && md5sum T.EXE FXDRIVER.EXE SHOWFILM.EXE && shasum T.EXE FXDRIVER.EXE SHOWFILM.EXE
```

(On macOS, `md5` in place of `md5sum`.)

At run time the desktop build loads the game's data files from the same
folder: PowerPacker pictures (`.PP`), AdLib music (`.CMF`) and the game's
text (`GERMAN.TXT`, which despite its name holds the English text in this
release). The text, fonts, masks and music are used in every mode:

| File | Size | MD5 | SHA-1 |
|------|-----:|-----|-------|
| `GERMAN.TXT` | 4,106 | `2aea0004475ec40ff0be4bc9c8883b91` | `c272a2400a4e371790194a7c7c9142fb93877c31` |
| `FONTS.PP` | 800 | `99a8786cad358284cd1b0280d91bb45f` | `e5d4edc968bf04b49bfeb4e211fbdf677ace777f` |
| `MASKS.PP` | 1,948 | `b69499e96f8bdb6718d9a0083f694b80` | `22df92bd78b80eecf88f3bd9b293ad52fd3c6bae` |
| `TRADINTR.CMF` | 28,510 | `172900ba511a67b5fd3ed483904afd3f` | `0f0454b191d374cf86cf3b115a13ceddb0e145f0` |
| `TRADMENU.CMF` | 14,641 | `e3e4be4052b253b13a65cba584a63a5d` | `0464d1beaaa67370ee9ce8b5c52380b6ed8f9fa9` |
| `TRAD_END.CMF` | 13,372 | `ed77f8097c3c4f30eea1362855c3bc42` | `dd4e02a20b5101efce7c5d0795e60f9743782489` |

The pictures come in two sets, chosen by the display mode. The default (VGA)
uses the `V-` set:

| File | Size | MD5 | SHA-1 |
|------|-----:|-----|-------|
| `V-ABEND.PP` | 12,824 | `f4d82ef98a3c0e82095ca718dd4ff255` | `2634cdc3b33e235736090746eba572ac0a43b0bf` |
| `V-AHANDG.PP` | 17,316 | `13626e96e3c8efc3448f51df3b20c006` | `eb3466e82f16276c99c7f73ab8cc219d68f4fe7c` |
| `V-ANBAU.PP` | 24,684 | `25cefd0aeaf481717825f6e694df91a4` | `68f28b81a255bb3913a09475780d514a5f67884b` |
| `V-BERGE.PP` | 12,848 | `88e68ff758839059e5f2d9e450cf6869` | `17480dc7bf2273edc1f4854dc2040c54dabf4cf8` |
| `V-BHANDG.PP` | 16,104 | `7bae2df315ec2726b530cde05f63e241` | `442ddb459a40a2b2f8a0c5347b7eda2192b8fd67` |
| `V-ENDE.PP` | 18,932 | `5326b4a7259d66b6bf5abdd7db4719d7` | `65959757d1cfc05fd3f6232c2d87040aff82b014` |
| `V-FATMIK.PP` | 17,568 | `fb05497d388916438c8cd96d9ff9ffb8` | `fa08cab97881a44033e66a7bd1874df62e4310f2` |
| `V-KAMPF.PP` | 17,368 | `c50714ba0521d6663a607daa9468cf37` | `51564eb284d946c4f5f2899d92f605f475602315` |
| `V-MENU.PP` | 9,064 | `60c60f359ca01dd0e969926ae68b9103` | `2c89546f7c94db0f4ae6383775834da609be906f` |
| `V-RAKETE.PP` | 16,044 | `a787909d7a9696c95583b6161da4031b` | `c3b111149c308ff23360ade6132dd06f1642dbb5` |

`./build/traders EGA` uses the `E-` set instead:

| File | Size | MD5 | SHA-1 |
|------|-----:|-----|-------|
| `E-ABEND.PP` | 5,440 | `928498aff4154c0e58578957894bcaa2` | `73ced311f9b1e8469a0a2209fa83a6f909b1e588` |
| `E-AHANDG.PP` | 13,236 | `e201f51d5b3d17c7013ad55edd7afde3` | `a78dfe01c0b5cbb6a1ad44ccb657c8c969860ce9` |
| `E-ANBAU.PP` | 19,380 | `19c714b2198c4572ac86bd7e9a94bcbd` | `48016393f1fe578e977f557606175a6ca6d18d51` |
| `E-BERGE.PP` | 5,960 | `3c79b2273f9580459a6b44047b03f405` | `24b4eb643731be149c85dd1b3ec2225f39ad2a56` |
| `E-BHANDG.PP` | 10,556 | `eab7bf5525d951bdbd2649c4b248b1a4` | `dc8156ad424584a66e2fe89fb176e23ba951a89f` |
| `E-ENDE.PP` | 11,936 | `ee620187e813dcdc88b1cd0a0875e613` | `95eadd98053b7b5075d4c1e7b3710b8f222b0f20` |
| `E-FATMIK.PP` | 8,180 | `412270e0dfff01e61d2447573c731e29` | `4c127c262446a4da3dc89b03a51570c01712d7d5` |
| `E-KAMPF.PP` | 13,696 | `631838db36eeb7bbb4679e159beda8c3` | `0e3dfda48c0f40301c1d2452011df9872c3e5e20` |
| `E-MENU.PP` | 6,096 | `ad039d8e78b28c7bfb6fbf1cae7f284c` | `e1496d7b8832835856036f06e9e5227bb7201085` |
| `E-RAKETE.PP` | 12,336 | `4b4770f25e36a2878c025a9ca2dd921d` | `63413d0aa7f01908e6db22fea42c19e1632c8a9c` |

The lift tools read the executables from there, and `./build/traders`
loads the game's data files from there at run time. `original/` is in
`.gitignore`.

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

```mermaid
flowchart LR
    game[("Traders game files<br/>archive.org release")]

    subgraph decomp["traders-decomp"]
        direction TB
        pcrecomp["vendor/pcrecomp<br/>(submodule)"]
        lift["lift tools<br/>tools/*.py"]
        gen["lifted C<br/>src/recomp/gen, gen_fx, gen_sf"]
        shared["shared host code<br/>src/recomp runtime, dos_host.c,<br/>vga.c, crt_native.c, gamefont.c"]
        desk["desktop front end<br/>main.c, audio.c, options.c"]
        bin["./build/traders<br/>(SDL2)"]
        pcrecomp --> lift --> gen
        gen --> bin
        shared --> bin
        desk --> bin
    end

    subgraph pocket["traders-pocket"]
        direction TB
        sub["decomp/<br/>(submodule, pinned commit)"]
        fwfront["firmware front end"]
        fw["traders_fw.bin<br/>(clang, RISC-V)"]
        mkpack["tools/mkpack.py"]
        data["traders_data.bin"]
        soc["SoC from the SkyRoads core<br/>Hazard3, jtopl2, VGA scan-out"]
        bit["bitstream<br/>(Quartus)"]
        sub --> fw
        fwfront --> fw
        mkpack --> data
        soc --> bit
    end

    game --> lift
    game --> bin
    game --> mkpack
    decomp -. "git submodule" .-> sub
    fw --> device["Analogue Pocket"]
    data --> device
    bit --> device
```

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

## AI usage

The tools, the host code, the changes to the pcrecomp runtime and these
docs were written with [Claude Code](https://claude.com/claude-code), Anthropic's
AI coding agent (Claude Opus). Every commit in this repo carries a
`Co-Authored-By: Claude` line.
