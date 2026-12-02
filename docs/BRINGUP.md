# Bring-up log

## Recon

- `T.EXE`: MZ, 208,160 bytes, header 0x3600, 3,427 relocations, entry
  `0000:0000` = Turbo C `c0` (`mov dx, 29D2` = DGROUP). Not packed.
  "Turbo C++ - Copyright 1990 Borland Intl." / "(C) 1992 BY LINEL SWITZERLAND".
- Code `0x00000-0x29D20` (image offsets), DGROUP `0x29D20-0x2F720`, SS `2F6A`.
- Command line (DGROUP `0x91D..`): `VGA`, `EGA`, `TANDY`, `TANDY_EMU`, `BEEPER`.
  Graphics mode in `DGROUP:090E` (0 EGA, 1 VGA, 2 Tandy, 0x63 Tandy emu),
  autodetect at `fn_0EC87` via `int86(0x10)` (AX=1A00h, then AH=12h BL=10h).
- EXECs `showfilm.exe` (the intro) before the game.
- Sound: AdLib probe at `388h` and FXDRIVER. Music in `.CMF`.

## Function catalog

| Source | Functions in code |
|--------|-------------------|
| pcrecomp `analyze.py` (prologue scan) | 990; far calls 3,214/3,217 resolved |
| Ghidra 11 auto-analysis | 1,089 |
| Lift (after promotion) | 1,130; agrees with Ghidra on 1,082 |

Promotion, in `tools/lift_traders.py`: direct far/near call targets that are
instruction boundaries, Ghidra starts that a direct call lands on (the asm
modules: the keyboard-ISR installer at `0x28BC2`, the `0x24C3` segment's
helpers), calls out of the startup, and `EXTRA_ENTRIES`: run-time dispatch
misses checked by hand (the INT 8 ISR `0x28FA6`, the ISR at `0x27E2F`, CRT
multi-entry routines).

## Decisions

- **Load at a real segment.** DinoPark's driver loads the image at linear 0,
  on top of the IVT and the BIOS data area. Traders loads at `0100:0000` (PSP
  at `00F0`) as DOS would: the lifter rebases relocated immediates
  (`reloc_words`/`load_seg`), `SEG_xxxx` = `IMGSEG(xxxx)`, literal far targets
  go through `IMGSEG()`, and `recomp_dispatch` subtracts `LOAD_SEG` to get
  back to an image offset.
- **`int86` thunks run in the dispatcher.** Borland's `int86x` builds
  `55 CD nn 5D CB` (`push bp; int nn; pop bp; retf`) on the stack and far-calls
  it. `host_dispatch_fallback` recognises the bytes and does the interrupt,
  which covers every `int86`/`intdos` caller at once.
- **`_setargv` is native** (`src/host/crt_native.c`, `fn_05F73`). It pops its
  own return frame and allocates argv on the stack. The native version leaves
  the guest stack exactly as the original does.
- **Planar VGA** (`src/host/vga.c`) with `RECOMP_MEM_HOOK`: map mask, read map,
  latches, write mode 1, bit mask, CRTC start address and offset.

## Runtime changes to the vendored recomp16

`src/recomp/dos_compat.c`: INT 10h `10xx` DAC, `12h/BL=10h` and `1A00h` VGA
identification; INT 21h `1Ah`/`2Fh` DTA, `4Eh`/`4Fh` find first/next, `44h/00`
IOCTL, `62h` from the real PSP, `4Ch` exits; case-blind path resolution that
maps `C:\TRADERS\` to the game directory. Handlers renamed `dos_int_handler`,
`dos_port_in8`/`out8` so the host can wrap them.

## Session 2 fixes (2026-11-30)

| Symptom | Cause | Fix |
|---------|-------|-----|
| `fn_29090` (huge `memcpy`) returns with BP/SP smashed | count `0x009E03D2`: the PP unpacked size, read with `lseek(fd, -4L, SEEK_END)`, came back as garbage | vendored `dos_compat.c` built the offset as `(long)(uint32_t)`, +4 GB on a 64-bit host; now `(long)(int32_t)`. **Same bug upstream in pcrecomp.** |
| Long division returns its inputs | Borland `LDIV@`/`LUDIV@`/`LMOD@`/`LUMOD@` (far + near entries) all `jmp` into a shared body at `0x05D33` that was never a function | native in `crt_native.c` (`OVERRIDES`) |
| Timer ISR spins forever | sound ISR `0x294C1` was given the previous module's CS (`2917`), so `mov ax,cs / mov ds,ax` read its ring buffer 0x2F0 bytes low | an unseeded function now takes the highest relocation-listed code segment at or below it |
| Menu ignores keys, game crawls | `recomp_dispatch` was a linear scan, and the sound driver's command table (`2946:032D`, 80 entries for bytes 80h-CFh) pointed at unlifted handlers | O(1) dispatch table; `CODE_TABLES` lifts every table entry |
| Stack overwritten with pixels after Return | the line drawer stores a label in `[bp-4]` and does `jmp word ss:[bp-4]`; lifted as a global dispatch it missed and returned with the frame unbalanced | any in-function indirect `jmp` becomes a local `switch` over the function's own label constants |
| misses never logged | the miss filter stopped at the last function start | it now covers the whole code area up to DGROUP |
| ISRs / driver entries missing | INT 9 handler `0x28C05`, graphics-driver vector targets `0x286CC/286DD/28874`, `retf` stub `0x28FDC` | `EXTRA_ENTRIES` (forced, no boundary test) |

## Where it stands

**It plays.** Boots, main menu, control menu, a new game; with four computer
players it runs unattended through the market screens, the island, transitions
and the Weekly Balance chart (60 s soak, 0 dispatch misses). A human player
works: the game's own INT 9 handler gets every make/break code. Window and
headless both work.

Test recipe:

```bash
TRAD_HEADLESS=1 TRAD_WATCHDOG=62 TRAD_KEYS="4000:Return" \
TRAD_SHOTS="10000:work/g1.bmp,30000:work/g2.bmp,60000:work/g3.bmp" ./build/traders
tools/shots.sh work/strip.png work/g1.bmp work/g2.bmp work/g3.bmp
```

`TRAD_KEYS` takes SDL key names; `tools/fn.sh XXXXX` lists a lifted function
compactly, `tools/disas.py START END` disassembles by image offset.

## Session 3: sound (2026-11-30)

**How Traders makes sound.** `DGROUP:0910` is the sound mode: 1 = AdLib (the
default when the AdLib detection at startup passes), 0 = PC speaker (the
`BEEPER` option).
- AdLib: music only, through FXDRIVER, Linel's resident CMF player on `INT 64h`
  (0 = play song at CX:BX, 0x10 = instrument buffers, 0x18 loop, 0x1A/1 start,
  3 stop, 0x12 status). Its timer ISR is hooked into INT 8 when a song starts,
  ahead of the game's own. `TRADINTR.CMF` plays on the title, `TRAD_END.CMF`
  at the end of a game; play itself is silent, as on DOS.
- Speaker: T.EXE's own module at `0x29460` (queue of effect IDs, PIT channel 2
  + port 61h), ticked from the game's timer ISR.

**What was built.**
- `tools/lift_traders.py` and `tools/analyze_traders.py` take a target:
  `TRAD_TARGET=fx` lifts FXDRIVER into `src/recomp/gen_fx/` with every symbol
  prefixed `fx_`. It loads at `9000:0000`; T.EXE's top of memory drops to
  `8FF0`. The host runs its startup until INT 21h/31h (TSR), then starts T.EXE.
- `host_dispatch_fallback` routes a far call/jump into the other program's
  dispatcher. It refuses only an address already being routed, so ISR chains
  can cross back and forth.
- `src/host/opl2.c`: a YM3812 emulator (envelopes, FM/AM, feedback, KSL, AM/VIB,
  waveforms, rhythm, timers + status). Each AdLib port access advances the
  timers by 1 us, which is what detection's delay loops count on.
- `src/host/audio.c`: renders to "now" before every register write; SDL queue,
  WAV recorder; PC speaker square wave.
- INT 8 now fires at the rate the guest programmed into the PIT (72.8 Hz here).

**Bugs found on the way.**

| Symptom | Cause | Fix |
|---------|-------|-----|
| FXDRIVER install took 40 s | its `malloc` shared body (`0x2574`) and `_setargv` (`0x2803`) are the same Borland multi-entry code as T.EXE's | entry + the native `_setargv`, now one routine with a per-program layout of c0's globals |
| every INT 64h ignored | the host only accepted guest vectors below segment 9000 | up to 9E00 |
| INT 64h never reached code | handler (`0x427D`), its body past the embedded "$FXDRIVER" signature (`0x42B3`), timer ISR (`0x3B82`) are only known at run time | `EXTRA_ENTRIES` for fx |
| T.EXE's stack 6 bytes low after each INT 64h | lift16 compiles `iret` as a bare return, leaving FLAGS/CS/IP on the stack | `int_handler` unwinds the frame (FLAGS from the stacked copy) |
| audio time 4x too fast, never rendered | `counter * 1e6` overflowed 64 bits on a ns counter; pump ran before init | `host_us()`; init before the driver loads |

**Checking it without listening.** `TRAD_KEYLOG`: in 20 s of the title theme,
1,024 key-ons, all 9.5 cents sharp (a constant: Linel's F-number table is for
a 50 kHz clock, so the real card is the same) on E, B, G, A, D: E minor.
`TRAD_WAV` + peak per second shows the intro, silence in play, the end theme.

## Session 4: speed (2026-11-30)

Reported: the game and its music ran too fast.

**Game speed.** The vendored VGA model flipped the vertical-retrace bit of
`3DAh` on every read, so every "wait for vblank" (87 polling sites) passed at
once. `src/host/vga.c` now answers from the host clock: a 70.086 Hz frame,
retrace for its first 0.7 ms.

**Music tempo (4x too fast).** Measured with `TRAD_KEYLOG` (now timestamped):
a note every 2 timer ticks, 27.5 ms at the game's 72.8 Hz. FXDRIVER's row
divider defaults to 2, so the songs are written for 18.2 Hz ticks (110 ms rows,
about 136 BPM). How DOS delivers 18.2 Hz: with its timer, the game also hooks
**INT 21h** (`0x2914D`) and answers get/set vector 8 itself. A driver that sets
INT 8 is stored as the game's chained handler (`cs:[414]`), which its ISR
calls every 4th tick. The host never sent INT 21h to a guest hook (lifted
`int 21h` called the DOS emulation directly), so FXDRIVER hooked INT 8 in front
of the game and got every tick.

Fixes:
- `dos_int21` (host) goes through a guest INT 21h hook if one is installed;
  the DOS emulation itself is `dos_int21_impl`.
- The IVT starts populated, as on a PC: every vector points at a stub BIOS
  handler `F000:E000+4n`. A hook chaining to the original vector reaches it,
  and the dispatcher runs the host service there and returns like DOS/BIOS
  (`retf 2`, keeping the result flags). INT 8's stub also runs INT 1Ch.
- `guest_int` unwinds an interrupt frame either way: a lifted `iret` (bare
  return, frame left) or a stub that already popped it.
- The PIT model accepts counter bytes after any control word, like the chip.

**Found on the way: the game's own AdLib effects.** In AdLib mode the game's
timer callback is `0x0732`, an AdLib sound-effects interpreter in the startup
segment (where the miss logger did not look). Lifting it needed its command
switch (`mov bx,[bx+151Eh] / jmp bx`, DS = CS, 71h arms) inlined:
`DS_SWITCHES` in the driver, plus its per-voice routines (`0x1407`, `0x1408`,
`0x1461`, `0x148A`). Play now has sound effects; before, it was silent.

Result: note onsets every 110 ms in the title theme; INT 8 at 72.8 Hz with
FXDRIVER seeing 18.2 Hz while a song plays; no dispatch misses in either
program; BEEPER mode still plays its effects on the speaker.

## Session 5 (2026-12-01): the host split, and speed for the Pocket

The Analogue Pocket core (`../traders-pocket`) runs this lift on a 49 MHz
RISC-V soft CPU, which moved four things here, all shared by both builds:

- **`dos_host.c`**: the machine (loader, PSP, PIT, interrupt delivery, BIOS
  stubs, dispatcher fallback, TSR install, INT 8/9 from the poll) moved out
  of `main.c`, which is now only the SDL front end. Same counters and
  pictures as before (INT 8 2,214 in 32 s, 0 misses).
- **`vga.c`** keeps the four planes interleaved, one 32-bit word per byte
  address: a write is one masked word update, and the displayed page in
  chunky order is a row copy (`vga_compose`), which the Pocket needs at
  70 Hz.
- **`cpu.h`**: with `RECOMP_MEM_HOOK`, the A0000-BFFFF range test is inline
  and the hook is called only inside it; `mem_read16/write16` take a plain
  two-byte path elsewhere (and wrap the offset at 64 KiB, as before only
  with the hook).
- **Native routines** (`crt_native.c`, `OVERRIDES` in the lifter): the
  PowerPacker decrunch (`0x2917A`), the huge-pointer memcpy (`0x29090`) and
  the chunky-to-planar row converter (`0x27CAB`). Lifted, they were 80% of
  loading on the Pocket (a picture in over ten seconds). Each is checked
  against its lifted body (`tools/native_check/lifted.c`) on every call with
  `-DTRAD_NATIVE_CHECK=ON`: registers and all 1 MB equal, below SS:SP
  excepted, polls suppressed in the reference run. No mismatches from boot
  through a game.
- `host_poll_irqs` keeps the BIOS tick and the PIT period without 64-bit
  divisions; the 3DA retrace phase is 32-bit.

## Session 6 (2026-12-01): the intro film

T.EXE's `fn_18AFF` runs `spawnl(P_WAIT, "showfilm.exe", "showfilm.exe",
"1", NULL)` (`"4"` for EGA, `"2"` for Tandy) before loading anything else,
then calls `fn_230B7(150)`. The film used to be skipped because EXEC failed.

- **SHOWFILM.EXE** (unpacked by `unexepack.py`: 101,120 bytes, CS:IP
  `0000:0001`, 15 relocations) is about 1.6 KB of hand-written asm in
  segment 0, then data. The tail's digit picks the film: `1` is EGA/VGA,
  mode 0Dh. A PowerPacker stream at `0E45:A4AC` is decrunched in place to
  `0E45:0064` (its own decrunch, a far C-style routine, not T.EXE's). Frame
  deltas are decoded into an off-screen copy of the four planes at
  `0088:0000`, which is copied to A000 through the Map Mask every fourth
  retrace. Frames 25 and 26 flash the 16 DAC entries white and fade them
  back. It reads no keys, so it cannot be skipped, as in the original.
  The `3` path is Hercules (B000, ports 3B8/3BF); other digits are mode 5
  or the Tandy films from the stream at `0888:0000`.
- **Lift**: `tools/lift_showfilm.py`, a small driver on lift16's `Lifter`
  with the 19 routines listed by hand (there are no prologues to find).
  Routines that fall into each other (`0268` -> `026B` -> `026E`, the
  call-next idiom for 4/2/1 retrace waits) are each lifted over the whole
  range. Names are `sf_XXXXX`, the image is fixed at `7290:0000`.
- **EXEC** (`dos_host.c`, `dos_exec`): INT 21h/4B00h is answered for
  SHOWFILM.EXE only. It saves 7280:0-8FF0:0 (the child's PSP, image and
  minalloc: 8FEDh) and the environment, loads the child with the command
  tail from the parameter block, runs `sf_00001`, and catches the child's
  INT 21h/4Ch in `host_exit` with a longjmp. Then it puts everything back,
  including the parent's registers, and clears CF; 4Dh returns the exit
  code. Borland's `spawn` also calls 29h (parse a filename into an FCB);
  it is answered with blank FCBs. The game's far heap does not reach the
  child's range at that point (`TRAD_VERBOSE`: 0 bytes in use), and the
  game's INT 8 and INT 9 keep running during the film, as under DOS.
- **Mode 0Dh** (`vga.c`): the same interleaved planes, 40 bytes a row, one
  bit per pixel per plane, leftmost in bit 7. The attribute palette
  registers (INT 10h/1000h and 1002h, added to `dos_compat.c`) sit between
  a pixel and the DAC; `vga_compose` expands 8 pixels per word with a
  nibble table. The SDL renderer treats 0Dh as graphics.
- Result: the Linel logo film (about 4.3 s), then
  the loading screen as before. No sound during the film; the game opens
  TRADINTR.CMF after it, as the original's order of calls has it.

## Session 7 (2026-12-01): saving

- The Disk Menu (F8) is a main-menu item. In a game, Backspace at the
  Weekly Balance goes back to the main menu with the game kept: INT 9
  (`2AD2:0045` in the original) keeps a held-key table at `ds:3D75` indexed
  by scancode, and `ds:3D83` (scancode 0Eh) is what `285c_01ed` and the
  Weekly Balance's wait check. The "game in memory" warning waits on
  N (`3DA6`) or A / V (`3D93`, `3DA4`); its English text says O, which the
  game never checks.
- Saving said SAVING ERROR: Turbo C's `open(O_CREAT|O_TRUNC)` asks INT 21h
  AH=43h (file attributes) first, which `dos_compat.c` did not handle; with
  carry left clear it took the file as existing and opened it with 3Dh,
  which failed. 43h now answers from an `fopen` probe (so the Pocket's file
  layer answers it too). Checked: save, load in a new run, continue (A),
  back to the menu and save over the file.

## Session 8 (2026-12-01): which menu is running

- Every menu reads a few keys of its own from the INT 9 table (`ds:3D75` +
  scancode). Listing each lifted function's reads of that table gives the
  menus and their keys: main menu `2A18:023A` (F1-F4, F6-F9, Q, Return),
  difficulty `049B` (F1; F5-F10 only at the custom level, 08EA = -1, shown
  as U, which the original's text never mentions), preferences `0ABA`
  (F1-F6, cursors for the playfield size, S for sound), disk menu `10FE`
  (L, S), info `1269`, warning `12AC` (N, A, V), control menu `1A23` (F1-F4),
  joystick calibration `1FC2:000E` (Esc); in play the players' sets
  (`1F85:000A`), Backspace, F10, and everywhere P (pause: press, release,
  press), keypad + (skip the retrace wait) and keypad - (four more).
- `tools/lift_traders.py` `SCREENS` lifts those loops as `fn_X__screen` and
  wraps them: `host_screen_enter/leave` (`src/host/screen.h`) keep
  `g_screen`, so the Pocket can send different keys per menu. Nothing else
  in the lift changed (one new function, `fn_02956`, a lone `retf`, comes
  from the analysis data being newer than the last lift).
- The text: all of it, English included, is GERMAN.TXT, read into a
  4,516-byte buffer (`2A18:18BC`, parsing stops at 4,500 bytes or 304
  lines); '@' and '*' end a panel. The custom level's six labels (F5:-F10:)
  are strings in T.EXE at DS:0C7B. The font has A-Z, 0-9 and
  `! " # $ ' ( ) + , - . / : ; = ?`, nothing for `< > %` and no lower case
  (those draw other glyphs).

## Session 9 (2026-12-01): an Options panel

- The desktop build has an Options panel on the backtick key
  (`src/host/options.c`): drawn over the picture through a new
  `Platform.overlay` hook (`sdl_platform.c`), on the game's 320x200 grid, in
  the game's own fonts: FONTS.PP (PowerPacker, unpacked by a small C port of
  the decruncher) is 2,150 bytes, the headings' font (ASCII 32-91, 12 rows
  of 16 bits) then the menu text's (ASCII 32-102, 5 rows, one 16-bit word a
  row, 5 pixels wide). Read from the game folder at start, not copied into
  the source; without it the panel falls back to the 8x8 text-mode font. While it is open, `pump()` loops on the window and
  the game is stopped; `host_us()` leaves that time out, so the game's timers
  do not rush to catch up, and the audio queue runs dry.
- Keys reach it as XT codes (`options_key`), so `TRAD_KEYS` can drive it:
  `TRAD_KEYS='1500:`,2200:Return,3500:`'` opens it, toggles the first line,
  closes it.
- First option: skip the intro film. It sets `g_film_skip`, the hook the
  Pocket's Core Setting uses: the EXEC of SHOWFILM is answered as if the
  film had run (exit code 1). Saved in `work/options.cfg`; `TRAD_NOFILM`
  still works as before.
- Second option: Alternate Keys. The players' input routine (`fn_0F85A`,
  `1F85:000A`) reads two keyboard sets from the INT 9 table: RIGHT KEYS the
  cursor keys (bits 1 right, 2 left, 4 up, 8 down) and Ins/keypad 0 to fire
  (16); LEFT KEYS X right, Z left, Q up, A down and Space to fire. With the
  option on and `g_screen` at SCREEN_PLAY, `options_map_key` sends Space
  and Right Shift as Ins, W A S D as Q Z A X, and J and Left Shift as Space
  (make and break; the ASCII for INT 16h follows, except that Space and J
  keep their own). Only `fn_0F85A` reads Space and Ins from the INT 9
  table, so taking Space for the right keys' fire costs nothing else. A break goes out as the code its make was
  sent as, so a key held while the screen changes is not left down. In the
  menus the letters are left alone. `TRAD_VERBOSE` logs each scripted key
  with the code the game gets.
- Third option: Mute sound when paused. The game's pause is one routine,
  `fn_23177` (`22F3:0047`, called from 22 places): if P is down it waits for
  P to be released, pressed and released. `tools/lift_traders.py` `PAUSES`
  wraps it like the menus: `host_pause_enter/leave` (`screen.h`) keep
  `g_game_paused` set while it waits (re-lift: only that function changed).
  With the option on, `pump()` silences the output (`audio_set_mute`); the
  OPL2 and FXDRIVER keep running, as in the original, so the music has moved
  on when the sound comes back. The WAV recording is not muted.
- Fourth option: Show game paused. While `g_game_paused` is set, the
  overlay hook draws the picture under dark grey (alpha 176) and GAME PAUSED
  centred in the headings' font. The pause loop polls through RECOMP_TICK,
  so the window keeps being drawn while the game waits.

## Session 10 (2026-12-01): FAT-MIKE'S PRICE

- The trading screens' sign reads "FAT-MIKE'S PREIS:$" in the original's
  English release too: it is not text (it is in neither GERMAN.TXT nor
  T.EXE) but pixels in both trading sheets, V-AHANDG.PP (P's top left at
  10,183, palette index 7) and V-BHANDG.PP (251,32, index 5), in a 5-row
  lettering of one colour on black.
- `sign_price` (`crt_native.c`), after `fn_2917A` unpacks a sheet, repaints
  it as PRICE, exactly as Linel lettered it in a later English edition
  (below): P and R one pixel right, I and E moved from PREIS, a C 3 wide,
  the colon and $ untouched (PREIS: P 0-3, R 5-8, E 10-12, I 14, S 16-19;
  PRICE: P 1-4, R 6-9, I 11, C 13-15, E 17-19). The result is byte for byte
  that edition's V-AHANDE.PP / V-BHANDE.PP (53 pixels from ours). A sheet is
  recognised by the hash of its 20x5 letter mask at those places
  (0x586CD757, the same in both), so no other picture changes and no game
  pixels are in the source. Shared with the Pocket firmware. Not in the
  TRAD_NATIVE_CHECK build, which compares the routine with its lifted body.
  The EGA sheets (E-*.PP) are not patched: both ports run in VGA.
- The editions in `reference/`: the two "(1992)" zips are one file, the
  copy in `original/`. "(1991)(Merit Software)" is the German release: the
  same 30 files but `german.txt` in German (its warning reads "A: Altes
  Spiel fortsetzen", which is where the A key comes from).
  "DOS_EN" is a later English edition: no SHOWFILM, the text as
  ENGLISCH.TXT (the same as our GERMAN.TXT, O included), the trading sheets
  as V-AHANDE/V-BHANDE with PRICE, and a different T.EXE build (190,176
  image bytes against 194,336, 3,394 relocations against 3,427; only a third
  of it matches ours at aligned positions, so every address moved). The
  lift stays on the 1992 T.EXE.

## Session 11 (2026-12-01): the warning's O

- The "game in memory" warning says "O: CONTINUE OLD GAME", but its loop
  (`2A18:12AC`, SCREEN_WARNING) reads N, A and V, never O: in the original
  too, O does nothing (A is the German "Alt"; the Pocket's text says A).
  The desktop now sends O as A on that screen (`options_map_key`, always,
  not an option), so the key the screen names works; A and V still do.

## Session 12 (2026-12-01): the fonts shared

- The FONTS.PP unpacker and glyph drawer moved from `options.c` into
  `src/host/gamefont.c`, which the Pocket firmware compiles too: it draws
  GAME PAUSED while the game is paused, in the same heading font. The
  desktop panel is unchanged.

## Next

1. **Listen** in the window and compare against DOSBox: tempo (now derived
   from the game's own timer chain), instrument timbre
   (the OPL2 emulator is new), rhythm-mode drums, the balance of music and
   speaker. `opl2.c` is not bit exact; switch to a reference core if it
   sounds off.
2. **Intro**: compare the film's pace and palette against DOSBox.
3. **Long play test**: a full game by hand, preferences (music toggle `fn_1AEFA`),
   the German text option.
4. **pcrecomp upstream**: the lseek sign bug in `runtime/recomp16/dos_compat.c`
   and the `iret` frame handling are worth fixing in the toolbox itself.
