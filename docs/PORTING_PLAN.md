# Porting plan: Wirtualna Szkoła – Matematyka (YDP, 1998)

*Status: 2026-11-30, M0 and M1 done, M2 mostly done (Indeo 3 and the VR world format open), M3 done (interpreter dry-runs every handler on the disc), M4 engine core done (intro runs; PAGE3 components → M5). Follows [PORTING_GUIDELINES.md](PORTING_GUIDELINES.md) (cited as §n).
Every fact about the original carries an evidence label:
**[data]** = read from the disc bytes, **[code]** = traced in the EXE (with address), **[obs]** = seen in the
running original, **[guess]** = unconfirmed.*

## 0. Decisions for the project owner

These decide large parts of the plan (§"Decisions that belong to the project owner").

| # | Question | Answer |
|---|---|---|
| D1 | Target platforms | **Linux and Windows desktop** (decided 2026-11-30). No macOS, web or mobile builds, CI jobs or platform code. The engine is still one non-blocking step per frame (§6), because that also makes test-driving easy |
| D2 | Fidelity bar | **Pixel-identical** 640×480 output and exact behaviour (decided 2026-11-30); any later enhancement only as a switchable layer |
| D3 | Language / libraries / build | **C17 + SDL3 + CMake** (decided 2026-11-30), vendored deps. Indeo 3 decoding: **a ready-made decoder, minimal LGPL libavcodec** (decided 2026-11-30); no own decoder. Until packaging, the build links the system's libavcodec/libavutil (optional, `WSM_WITH_AVCODEC`); the minimal vendored build comes with M7 (needs downloading FFmpeg sources) |
| D4 | Licence of new code | **GPL-3.0-or-later** (decided 2026-11-30). Packaging/release process follows at M7; game data is never packaged |
| D6 | Glyphs the pages lack (typed text) | The original renders them with GDI from Arial, Arial Black, Arial Narrow, Times New Roman. **FreeType renders them from the player's own Windows fonts when found, else from bundled metric-compatible free fonts** (Liberation; Arial Black has no free equivalent) (decided 2026-12-01). Optional dependency `WSM_WITH_FREETYPE`; the fallback fonts are taken from the system until packaging (M7). The owner allowed downloading the FFmpeg (Indeo decoder) and Liberation sources for M7 (2026-12-01) |
| D5 | Is the image a faithful copy of a pressed disc? | **No physical disc available** (2026-11-30): the ISO (remastered by "ISO Commander 2004") is the only source. It has one data track; missing CD audio tracks cannot be ruled out, but no file or script references any (M2 cross-check) |

## 1. What is on the disc (inventory, first pass)

Image: `YDP_WS_MAT.iso`, ISO 9660 without Joliet/Rock Ridge, volume label `YDP_WS_MAT`, 319 365 × 2048 B
= exactly the file size, so one data track only **[data]**. 561 entries.

| Path | What | Port needs it? |
|---|---|---|
| `AUTORUN.INF` → `START.EXE` | Win32 PE launcher (1998-03-16). Looks up `[PROGRAM_DIRECTORY]` in `WSMatem.ini` in the Windows dir, then `WinExec`s `WSMatem.exe`, else `setup.exe` **[data: strings + imports]** | No (dropped) |
| `SETUP.EXE`, `SETUP.INS/.ISS/.PKG/.INI`, `_SETUP.1`, `_SETUP.LIB`, `_SETUP.DLL`, `_INST32I.EX_`, `_ISDEL.EXE`, `DISK1.ID` | InstallShield 3.0 (silent response file, one bitmap dialog). `_SETUP.1` is an IS3 "Z" archive. `SETUP.PKG` lists `WSMatem.exe`, `Przeczytaj.doc`, `MFC42.DLL`, `MSVCRT.DLL`, `OLEAUT32.DLL`, `wing32.dll` **[data]** | **Only to extract `WSMatem.exe`** (the real engine) and `Przeczytaj.doc` (readme) |
| `DIRECTX/` | DirectX 5 redistributable incl. Polish drivers (1997-07-14) | No |
| `DATA/DIRS.EXE` | Win16 NE MFC 1.x program **[data]**, used only as a CD marker: the EXE opens `<data dir>DirS.exe` and quits with "Insert CD ROM" if it is missing; nothing runs it **[code 0x40b916, obs]** | No (CD check dropped) |
| `DATA/START.PRJ` | Project file: page list (`page1.bdf`, `close.bdf`, …, ~636 strings) **[data]** | Yes |
| `DATA/*.BDF` (250 pages, 484 MB) | "YDP Board data file. Ver:1 1996.07." — one page/screen each: header, palette, components with their media, **script source**. Spec: [formats/bdf.md](formats/bdf.md) **[data, code]** | Yes – core |
| `DATA/PAGE7A.BDF` | Not a page: byte copy of `DIRS.EXE`, used by a second copy-protection check (length compared with `DirS.exe`) **[data, code 0x40ba20]** | No (check dropped) |
| `DATA/*.GRP` (8 files, 65 MB) | Shared component groups loaded with `LoadGroup("grp.grp")` (cursors `Kursor10_…`, sprites, transparent videos, sounds) **[data]** | Yes – core |
| `DATA/V1..V9.AVI` (86 MB) | Indeo 3 (`IV32`) 640×480 @ 10 fps + PCM s16le 22 050 Hz mono, 6–64 s **[data: ffprobe]** | Yes |

### File naming **[data, partly guess]**

- `14_<topic>_<subtopic>_<n>.BDF` – exercise boards; topics `1`–`9`, `A`; `n` = step (some start at `0`).
  `14` is probably the product/series number **[guess]**.
- `PAGE*.BDF` – intro/menus (`PAGE1` plays `V1.avi` then `LoadPage("Page2.bdf")`, click → `Page3.bdf`);
  `PAGE8M*`, `PAGE9M*`, `PAGE10M*`, `PAGE15E*` sub-menus.
- `PAN_W*.BDF` – panoramas (`RuchPanoramy`, `StopPanoramy` in scripts).
- `WYDRUK.BDF` – printing ("wydruk"), `KONIEC.BDF` – end, `CLOSE.BDF` – exit.
- Cross-check task: every name referenced by `LoadPage`/`LoadGroup`/`PlayVideo`/`START.PRJ` must exist,
  and every unreferenced file must be explained (§2).

### Platform picture

- **Win32 (PE), Windows 95, 1998**, built with MSVC + MFC 4.2 (`MFC42.DLL`, `MSVCRT.DLL`) **[data]**.
  Win16 parts of §4 (NE set-up) do not apply.
- Graphics: **WinG** (`wing32.dll`) and an 8-bit palette per page: 106 different palettes on 250
  pages, art uses indices 0–235 **[data]** → indexed framebuffer, palette switched on page change
  (decided at M1).
- Sound: **DirectSound** (`CreateDirectSound()`, `ReleaseDirectSound()`, `Sound.PlayDSound(n)` in
  scripts) **[data]**. Unlike 16-bit titles, several sounds may overlap → a mixer is likely needed **[guess]**.
- Components are **OLE Automation objects** (`IDispatch` type info with method signatures stored in each
  BDF) **[data]**, hosted by MFC (`OLEAUT32.DLL`). Each class is its **own ActiveX DLL** installed from
  `_SETUP.1` (`SpriteHolder.dll`, `TransparentVideoHolder.dll`, … 20 in all), so component behaviour must
  be traced in those DLLs, not only in the EXE **[data]** (details in [RE_NOTES.md](RE_NOTES.md)).
- `WSMatem.exe` is the "GraphBoard" authoring tool and player in one; it runs as the player when
  `<data dir>Start.prj` opens. The data dir comes from `WSMatem.INI` `[SOURCE_DIRECTORY] dir=`
  **[code 0x4082d0]**.
- No existing open-source engine or extractor for YDP "Board" files was found (web search, 2026-11-30;
  ScummVM has none) — this is a from-scratch reimplementation (§1.1).

## 2. The key architectural finding: a script-driven engine

Each BDF ends with **plain-text script source** (CRLF, likely CP1250) **[data]**, e.g. `PAGE1.BDF`:

```
OnOpenPage() { ReleaseDirectSound(); Video_Holder.Play(0); }
VOID Video_Holder.TheEnd(int videoID)      { LoadPage("Page2.bdf"); }
VOID Video_Holder.MouseClickOnDown(int id) { FadeScreen(0,0); CreateDirectSound(); LoadPage("Page3.bdf"); }
```

The language is a C/C++ subset: `int`, arrays (`int taskPoints[200]`), `CRect` with `SetRect`/`.left`,
CString-like methods (`Format`, `GetString`, `SetString`, `GetLength`, `Compare`), `if/while/switch/
break/return`, user functions, page-level event handlers (`OnOpenPage`, `OnClosePage`, `OnTimer`,
`OnKeyDown`, `OnKeyUp`) and component event handlers (`void Sprite_Holder.InPlace(int id,int x,int y)`).
Notable semantics already visible **[data]**: "variables defined in `OnOpenPage` are global for this page";
a guard `if (IsProject() == 0) { int taskPoints[200]; … }` suggests some variables survive page changes;
the same variable is declared twice in one handler (`int indexGlob`).

So per §10 ("bytecode engine"), the work is **decode the containers + implement an interpreter for the YDP
script dialect + implement the component classes and built-ins**. The runtime parses the **source text**
when a page loads: its error messages carry source line numbers ("Precompiler error: %s in line:%d") and
the INI's `[DEBUG]` section shows a variables window and an output window **[data: strings, obs]**.

### Component classes and API surface (call counts across all BDF/GRP, first pass) **[data]**

| Class | Methods / events seen |
|---|---|
| `Sprite_Holder` (176 files) | `ShowSprite`, `HideSprite`, `MoveTo`, `GotoXY`, `ChangePhase`, `SetDeep`, `GetPosition`; events `MouseMoveIn/Out`, `MouseClickOnDown/Up`, `InPlace`, `EndAnimation` |
| `Bitmap_Holder` (145) | `ShowBitmap`, `HideBitmap`, `MoveTo`, `GetPixel`, `EnableDrag`, `DisableDrag`; events incl. `MouseDrop4(id,l,t,r,b)` |
| `HotSpot_Holder` (135) | `MoveTo`, `EnableHotSpot`, `DisableHotSpot`, `PointInHotSpot`; events `MouseMoveIn/Out`, `LeftButtonClickOn(Up)` |
| `Text_Holder` (71), `EditBox` | `SetText`; `EditBox.SetText/SetFocus/SetMask` → **runtime text and text input** |
| `Region_Holder` (28) | to decode |
| `Sound_Holder` / `Sound` (24) | `PlayDSound`, `Stop`; event `EndPlaySound` |
| `Video_Holder` (9) | `Play`, `PlayFromTo`, `NewOpen/NewPlay/NewStop/NewClose`; events `TheEnd`, `MouseClickOn(Down)` |
| `Transparent_Video_Holder` (groups only) | `Play(id,…)`, `Stop`, `Show/HideFirsLastVideoFrame` (sic); event `TheEnd` — 4 206 calls, the main animation mechanism; stored inside GRP files, format unknown |
| Built-ins | `LoadPage`, `LoadGroup`, `CloseGroup`, `SetCursor`, `SetTimer`, `FadeScreen`, `PlayVideo`, `Random`, `DisableScreen`/`EnableScreen`, `IsProject`, `Create/ReleaseDirectSound`, … (full list to be generated by tool) |

## 3. Milestones

Each milestone ends with a comparison against the original (§8, rule 10), not "it compiles".

### M0 — Tooling, extraction, oracle (no port code yet) — *done 2026-11-30*
Commands and findings: [RE_NOTES.md](RE_NOTES.md).
1. ✅ `tools/manifest.py` (with `tools/iso9660.py`, the Python reference for the VFS) → `docs/manifest.tsv`;
   557 files, hashes agree with 7-Zip's extraction.
2. ✅ `tools/extract.sh` + `tools/is3extract.py` (own InstallShield 3 / PKWARE DCL reader instead of
   `unshieldv3`; all 29 files decode to their recorded sizes). EXE hash recorded; version resource: "GraphBoard Application" 1.0.0.1, `GRAPHBRD.EXE`,
   © Young Digital Poland, Jarosław Kowalewski 1997.
3. ✅ `.gitignore` covers the image, `work/`, shots, traces, Ghidra project, Wine prefix.
4. ✅ Imports of the EXE and all 20 component DLLs. `DIRS.EXE` is only a CD marker; `DIRECTX/` unused.
5. ✅ Ghidra project `ghidra/wsmatem.gpr` (PE loader, MFC42 ordinals named automatically). Start-up, INI
   and CD check traced. The 15 component DLLs used by the pages were imported at M1.
6. ✅ (with known gaps) `tools/wine/{oracle_data,setup,run}.sh`: the original runs from launch through
   both intro videos to the player-name screen (`Page3`), screenshots captured. Gaps, worked around
   since: videos not visible under Wine (W1–W2 in RE_NOTES; movie areas are left out of comparisons,
   R2/R4); DirectSound output checked by its trace instead of a recording (M8 `sound_events.py`).
7. ✅ `Przeczytaj.doc`: troubleshooting only (DirectX, ACM audio codecs, MIDI controller).

### M1 — Skeleton, VFS, BDF container, viewer — *done 2026-11-30*
Spec: [formats/bdf.md](formats/bdf.md); checks: `tools/check.sh` (all pass).
1. ✅ CMake project: headless `wsmcore` (VFS, byte reader, dump, BDF + component readers),
   `wsm-tool` (ls/check/dump/dumpall/vfscmp), `wsm` (SDL3 viewer). C17, `-Wall -Wextra -Wpedantic
   -Wshadow`, no warnings. SDL3 comes from the system for now (3.4); vendoring is part of M7 packaging.
2. ✅ VFS with ISO 9660 and directory back ends; identical to the 7-Zip extraction (283 files outside
   `DIRECTX/`) and to `tools/iso9660.py`'s listing (557 files).
3. ✅ BDF container fully decoded: header, palette, background DIB, component list with event/method
   tables, the **data of all 14 component classes used on the disc** (traced in their DLLs, incl. the
   FontControl blocks inside TextHolder/EditBox), script source, script store. Python and C readers
   consume every byte of all 250 pages; canonical dumps byte-identical (252 936 lines).
4. ✅ Viewer: any page's background, any BitmapHolder item by name or with Tab; headless `--shot`.
   Background + palette match the original's screen pixel-for-pixel outside component areas
   (`PAGE3` vs Wine, see RE_NOTES).
5. ✅ Palette decision: per-page palette on an indexed framebuffer (106 distinct palettes).
6. Moved to M2: sprite image blocks (`SpriteHolder` images, version 3 records with phases), item
   transparency rule, header fields `h_100…h_11c`.

### M2 — All data formats — *done 2026-11-30*
Specs: [formats/grp.md](formats/grp.md), [formats/prj.md](formats/prj.md), [formats/bvf.md](formats/bvf.md),
sprite sections in [formats/bdf.md](formats/bdf.md). `tools/check.sh` compares C and Python on all
pages, groups, the project and every video frame (308 dump files, all identical).
1. ✅ GRP container (cursors + component list) — all 8 files to the last byte.
2. ✅ `START.PRJ` — first page, stale editor lists, product key (dropped check), project script.
   Reference cross-check: every reachable page and group exists.
3. ✅ Sprite image blocks (phases, frame strips) and sprite records (position, depth, visible).
   Viewer draws visible sprites; `PAGE3` matches the original except where scripts/animation act.
4. ✅ Transparent video = "Board Video File": decoded in Python and C, 220 streams, 5 704 frames,
   audio extracted (R3 retired as a format risk).
5. ✅ Identified: AudioHolder streams = RIFF WAVE; Sound = PCM/MS-ADPCM samples + `WAVEFORMATEX`;
   MultiBmp = raw 8-bit pictures.
6. ✅ VirtualRealityHolder world format (M5, [formats/bdf.md](formats/bdf.md)). BitmapHolder flags
   and transparency (M5), cursor row order (M6) and Indeo 3 decoding (libavcodec, D3) followed
   later; a reference from Intel's own codec is still missing (R2).

### M3 — Script language — *done 2026-11-30*
Spec: [script.md](script.md). The original interprets the **source text directly** (no bytecode);
a load-time "precompiler" records offsets. The port follows the same model (decided at M3: a text
interpreter with the same rules, not a C-precedence AST).
1. ✅ Lexical rules, keyword/type/event/built-in tables, program structure.
2. ✅ Precompiler (4 passes) in Python (`tools/script_pre.py`) and C (`src/script/precompile.c`):
   reproduces the event offsets, switch tables, handler offsets and user-function tables stored in
   all 250 pages; C and Python dumps identical (`tools/check.sh`).
3. ✅ Expression evaluation semantics: left to right, **no operator precedence**, `&&`/`||` end the
   expression early, result type = left operand's type.
4. ✅ Control flow `if`/`else`, `while`, `switch`, `break`/`continue`/`return`, incl. two original
   quirks (unchecked `)` after `if`, ignored result codes of unbraced `while` bodies).
5. ✅ Call inventory and static check (`tools/script_inventory.py`): all calls resolve except two
   faults in the original data (PAGE15E1, PAGE5B).
6. ✅ Part 2: declarations, variables and scopes, assignments, operand parser and literals,
   built-ins, user calls, component calls (`IDispatch`), `CString`/`CRect`/`CVarStorage` methods,
   conversions, runtime error behaviour traced (script.md §5a–§6).
7. ✅ C text interpreter `src/script/interp.c` behind a `ScriptHost` interface for the engine; unit
   tests of the traced quirks (`tests/interp_test.c`, ctest); dry run `wsm-tool scriptrun` over all
   2 371 handlers of the 250 pages: no crash (clean under ASan/UBSan), one failure — the known data
   fault in PAGE15E1, which makes the original quit too (script.md §7).
8. ✅ Followed in M5: `PrintBuffer`, the `CVarStorage` backend, event arguments. Left (script.md
   §8), none blocking: the `>=`/`>`/`!=` helpers are assumed to mirror `<`/`<=`/`==` (M9's solve
   scenarios exercise them); `Debug`, `SetDisplayMode` and `MessageBox` are not called on the disc.
   The planned comparison of variable values is replaced by the scenarios, which compare the user
   data file byte for byte.

### M4 — Engine MVP: intro → main menu — *done 2026-11-30*
Spec: [engine.md](engine.md).
1. ✅ Engine (`src/engine`, no SDL): project start, page changes on the 100 ms housekeeping timer,
   script timer, deferred actions, groups, blocking fades (input queued), cursor, page and component
   events (script.md §5e). SDL3 front end `wsm` (main callbacks) with a headless mode on a virtual
   clock (`--headless … --out DIR --every S --click S X Y`); the page viewer is now `wsm-view`.
2. ✅ Video_Holder: own AVI reader + Indeo 3 through libavcodec (system library for now, see D3),
   PCM sound to SDL; `MouseClickOn`/`TheEnd`. Intro timeline equals the Wine run (`check.sh` step 7).
3. ✅ Pixel comparison of PAGE3 with the Wine screenshot: static layers identical; 3.5 % differ, all
   in component state set by the script (eye mask, slider knob, traffic light, animation frames,
   edit boxes) — needs the component classes (M5). Movies masked (R2).
4. ✅ Since: blocking fades in the original's order, the header rectangle (doc+0x108: clips the
   background; that it also gates mouse events is a guess), timer granularity (decided: exact periods). Still **[guess]**, no known failure
   (page pass and scenarios pass through them): the fade-in palette after a page change and the
   picture while `DisableScreen` is in force (engine.md §Open). `MessageBox` is unused.

### M5 — All component classes and engine services — *done 2026-12-07*
Spec: [components.md](components.md). Done means every class and service the disc uses runs and
matches Wine where it was compared; whether every *page* behaves (each task accepts and rejects
the right answers) is M9.
1. ✅ Component framework in the engine (host interface: depth levels, draw, tick, hover/click
   routing, activation) and SpriteHolder (phases, animation, GotoXY moves, collisions, hover,
   clicks, drag, events) and BitmapHolder (draw, show/hide/move) — PAGE3 identical to Wine
   outside the animated cursor and the caret.
2. ✅ HotSpotHolder; AudioHolder/Sound on a software mixer (single voice per sound, EndPlaySound
   on the 100 ms poll); TransparentVideoHolder playback (TheEnd, first/last frame); CVarStorage
   (the original's file format); nested events keep the interpreter's switch/loop state. PAGE3's
   help path runs (robot video + speech + EndPlaySound).
3. ✅ EditBox (from M6) with FontControl and the glyph renderer (D6): PAGE3 → PAGE4 → PAGE5 as in
   the original (`check.sh` steps 9–10).
4. ✅ TextHolder (FontControl text drawing): identical to Wine on PAGE14 and 14_6_1_1.
5. ✅ MultiBmp and RegionHolder (free-hand and scripted regions, the DLL's line drawing); fixed
   Sound.dll's loop flag (+0x04: every Sound.dll sound used to loop, so no `EndPlaySound`).
6. ✅ Panorama (the 15 `PAN_W*` pages): the DLL's row-by-row warp, edge-zone panning, zoom,
   sprites drawn into the image; identical to Wine at open, after pans and at the zoom limit
   (`check.sh` step 13). The motion steps every 30 ms (the original: every loop pass).
7. ✅ SynchroText (the `PAGE15E*` read-aloud texts): GDI text through the glyph renderer,
   MS-ADPCM speech with markers, following and mouse scrolling; identical to Wine on 15E1
   (`check.sh` step 14).
8. ✅ VirtualRealityHolder (the ten `PAGE10M*` towns): the DLL's ray caster with its x87
   arithmetic (transparent walls and panel objects, animated objects, sky), walking, turning,
   `Crash`/`HotPoint`; identical to Wine on all ten opening views, walking and turning
   (`check.sh` step 15).
9. ✅ Page-by-page oracle pass (`tools/wine/pagepass.py`, M8): every page opened cold, 241 of 250
   identical to Wine at 3, 5, 8 and 12 s, the other 9 are movie pages (Wine shows them black).
   Fixed: `Random()` seeding (`srand(time(NULL))`), centring of the 638×478 pages, hover only
   after a mouse move (`--rest`), the EditBox caret clipped to its box (RE_NOTES §Page pass).
   Named screens with input (`tools/wine/scenario.py`, M8): 18 scenarios (6 tasks solved
   by dragging, typing and clicking with wrong answers first, help, the robot, the vehicle, the
   menu, logging in, saving, the museum, printing, leaving) identical to Wine at every shot and in
   the user data file (RE_NOTES §Named screens).
- All component classes, groups, sprites with drag/drop and `InPlace`, transparent videos, timers
  (`SetTimer` — exact periods, Win95 granularity not modelled: decided, engine.md §Timers), `Random` (MSVCRT `rand()`
  LCG, seeded with `time(NULL)` — done), DirectSound playback/mixing (sound starts checked against Wine's
  trace — done), panoramas, `WYDRUK` (printing → save PNG — done),
  user state (scores/`taskPoints` in `xxx.xxx` under `SDL_GetPrefPath()`, saved on close by `CLOSE.BDF` —
  done, byte-identical to Wine; `WSMatem.INI` holds only the font and debug windows: not needed).
- ✅ Self-test: every page opened through the engine (`wsm-tool survey`, M8).

### M6 — Text, input widgets, cursors — *done 2026-12-07*
- ✅ `EditBox` (typing, focus, caret, mask, clicks, hover, letter dragging), FontControl, runtime
  glyphs (D6), `WM_CHAR`. Dropped as unused on the disc: movable segments, the on-screen keyboard.
- ✅ `Text_Holder`, with the mouse scroll zones. Dropped as unused: its synchronised reading.
- ✅ Cursors: from GRP bitmaps selected by `SetCursor(n)`, drawn into the frame; animation rate
  matches Wine (engine.md §Cursor).

### M7 — Polish and packaging — *done 2026-12-08*
- ✅ Port additions clearly marked: fullscreen toggle (Alt+Enter, F11, `--fullscreen`; scaled,
  letterboxed; F10 or `--scale` picks pixelart, nearest, linear or integer scaling); without an argument the first `.iso` next to the program is played; start-up errors
  in a message box.
- ✅ Packages (2026-12-07): `-DWSM_VENDOR_DEPS=ON` (`cmake/vendor.cmake`, every version pinned
  there) builds SDL 3.4, FreeType 2.14 and FFmpeg 9.0's libavcodec/libavutil (Indeo 3 decoder
  only, no assembly, LGPL) from source, links them statically and bundles the Liberation 2.1.5
  fonts (Sans, Serif; 2.1.5 has no Sans Narrow). `cpack` in the build directory makes
  `wsm-<ver>-linux-x86_64.tar.gz` or, with `-DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake`,
  `wsm-<ver>-windows-x86_64.zip`: the player (static MinGW runtime, no console; a manifest sets
  the UTF-8 code page so paths with Polish letters open), `fonts/`, `README.txt`, `COPYING`,
  `licenses/` (each component's licence and `NOTICE.txt`, which also says the content belongs to
  its owners). Checked: both packages' headless frames and user data file byte-identical to the
  system-library build (the Windows one under Wine), unit tests pass under Wine, imports only
  Windows system DLLs.
- ✅ CI (`.github/workflows/build.yml`): every push builds both packages on ubuntu-22.04 (older
  glibc), runs the unit tests (Linux, and the cross-built ones on windows-latest, which also starts
  the packaged `wsm.exe`); when all pass on master the rolling `latest` release is replaced with
  that commit's packages, so it holds only the newest good build. Workflow artifacts are kept 7
  days. Tests needing the disc image stay local (`tools/check.sh`).
- ✅ (2026-12-08) Without an image argument and without an `.iso` next to the program, an
  open-file dialog (SDL's: the desktop portal on Linux, the system dialog on Windows) asks for the
  image; the choice is remembered in the user data folder (`disc.txt`) and used at the next
  start, and asked again if it no longer opens. The port's own icon (`tools/make_icon.py`,
  shapes only, nothing from the disc): window icon, `wsm.exe` icon, `wsm.png` in the Linux
  package with `install-desktop-entry.sh` (a menu entry for this user pointing at the unpacked
  folder). Settings: none needed so far (the original has none beyond the INI's font/debug
  windows); revisit if M10's players ask for any.

### M8 — Regression harness — *done 2026-12-07*
- ✅ Page survey: `wsm-tool survey` opens all 250 pages in the engine (each in its own process) and
  runs them on the virtual clock: errors, crashes, classes and methods not ported (`check.sh`
  step 11); `wsm --headless --goto PAGE`.
- ✅ Page pass: `tools/wine/pagepass.py wine|port|report` (opening screens of every page against
  Wine, seed search, per-region phase matching; `check.sh` step 17 with `WSM_PAGEPASS=1`).
- ✅ Named screens with input: `tools/wine/scenario.py wine|port|report|preview` and
  `tools/wine/scenarios/*.scn` (clicks, drags, typing; Wine's actions replayed at their real times;
  `check.sh` step 18; `state`/`close` and the user data file compared byte for byte): 101 scenarios
  (17 more with M9.2, 50 with M9.3, 14 with M9.4, 2 for the black desk after a town).
  Also `cursor_rate.py` (pointer animation rate) and `sound_events.py` (sound starts against Wine's
  DirectSound trace).

### M9 — Content correctness: every task, and the whole game — *done 2026-12-08*
The engine is done; what is not known is whether each of the 175 task pages (`14_<town>_*`, 11–36
per town) behaves as the original: a wrong answer rejected, the right one accepted, the points
stored, the next task opened. All 73 game units are played against Wine, and a playthrough to the
diploma (tasks.md).
1. ✅ Mechanics table ([tasks.md](tasks.md), `tools/tasks.py`, 2026-12-07): 45 stops (one game
   each, no shared scripts), split into **73 game units** by the inputs each page's own script
   takes (type, digit keys, drag, clicks on sprites/hotspots/bitmaps/videos/text, free-hand
   regions); `Random` in 39 units' own code; 6 units had a scenario, in towns 2, 6, 8 and A.
2. ✅ One solve scenario per mechanic not yet covered (a wrong answer, the solution, the user data
   file), against Wine (2026-12-08). Pages that draw their task with `Random`: the seed is traced
   from Wine's `srand`, answers are read from the port during the Wine run (`{VARIABLE}` in typed
   text, `when {VARIABLE}OPN` before any step). 17 scenarios: **23 units of 73 covered, every
   input combination but `drag+click-hotspot` on 14_5_5_2** (cards falling at random places; its
   input kinds are played by `drag_seeds`). Found and fixed (RE_NOTES §Task scenarios): headless
   input times truncated (actions silently dropped), TransparentVideoHolder mouse events missing,
   `Bitmap_Holder.GetPixel` missing (two dial pages could not be answered), the sprite hit test's
   bottom-edge read (a seed took the press meant for the one under it), Wine taking a press
   before the move sent with it (scenarios now move first).
3. ✅ A sample of further pages per mechanic (at least one per town), so a mechanic's variants are
   seen; the table records which pages are covered. **Done (2026-12-08)**: 27 more scenarios,
   town 7 visited (all five units), **50 units of 73** played (type 11/12, drag 8/12,
   click-sprite 6/11, type+drag 6/7), all identical to Wine. The harness reads moving targets
   from the port (`{@Sprite_Holder.N.x}` coordinates at the press, nested `when`, products,
   `{mask:maska}`). Found and fixed: `CString.Format` ignored `*` widths (14_8_4_2 advanced with
   no answer). **The 23 left (2026-12-08)**: 23 more scenarios, **all 73 units played**;
   sprite hit points (`{@Sprite_Holder.N.hx}`) for fluttering cards and fish, integer division,
   several `mask` lines, conditions on a vanished variable false, preview batching.
4. ✅ A full playthrough from a new player to the diploma (2026-12-08): `play_01_town1` …
   `play_14_exit`, one Wine session each, each starting from the user data file the previous one
   left under Wine (after `save_new_user`): sessions 1–10 log in, go through the desk and the
   computer to a stop in each town and solve its task (every round); session 11 starts from a
   prepared file with everything but one task done (`almost_done.xxx`, `tools/storage.py`) and
   solves it; 12 opens the score board and the diploma and prints; 13 the museum; 14 leaves
   through the room's door (credits, Exit). Every shot and every one of the 14 files identical
   to Wine (two shots leave out the conveyor's box during a video, a known lag under Wine).
Done when every mechanic has a passing solve scenario and the playthrough reaches the diploma
identical to Wine.

### M10 — Acceptance
1. A person plays the release packages (`latest`) on Linux and on real Windows 10/11 — not Wine —
   through at least one town, typing, printing, fullscreen, closing and logging in again; findings
   become scenarios or issues.
2. The 9 movie pages: compared against a real Windows oracle with Intel's Indeo codec if the owner
   provides a Windows 95/98 image (R2, R4); otherwise accepted as libavcodec decodes them and
   recorded as such.
3. Decide D6's gap: Liberation 2.1.5 has no Sans Narrow, so on a machine without Arial Narrow the
   Arial Narrow glyphs the pages lack are not drawn (R5).
Done when both platforms were played without open defects and every decision here is recorded.

## 4. Dropped on purpose
`START.EXE` launcher and INI lookup, InstallShield setup/uninstall, DirectX installer, the `DirS.exe`
CD check ("Insert CD ROM") and the `Page7a.bdf` length check, the `GetTickCount` anti-debugging check at start-up, the whole authoring mode
(page/group/project editors, script editor, debug windows), WinG/DirectDraw back ends (one SDL path),
printing via GDI (→ PNG), `Create/ReleaseDirectSound` device management (become no-ops or audio pause,
decision recorded). Features of the component classes that no page uses: EditBox movable segments
and on-screen keyboard, Text_Holder synchronised reading; built-ins never called (`MessageBox`,
`SetDisplayMode`, `Debug`).

## 5. Risks

| # | Risk | Mitigation |
|---|---|---|
| R1 | Script semantics: edge cases a page reaches only in its event handlers (confirmed quirks: no operator precedence, early-exit `&&`/`||`, left-operand result types — M3) | Traced in the EXE; every handler dry-run; opening screens and 101 scenarios identical to Wine. What is left is the handlers no scenario reaches: M9 |
| R2 | Indeo 3 (`V1–V9.AVI`): ffmpeg's decoder may not be bit-exact vs Intel's codec | Decided: link minimal LGPL libavcodec (D3). No Intel-codec reference available under Wine, so video areas are masked in regression; revisit only if a Windows VM with the original codec becomes available |
| R3 | Transparent videos (4 206 script uses) | Retired: format solved (M2), frames identical in the page pass and scenarios, soundtrack starts match Wine's DirectSound trace (M8) |
| R4 | Wine is the only oracle: no Indeo 3 codec (movies black), fades calibrated to the machine, timers ≈101 ms | Movie areas and mid-fade frames left out of comparisons; a second oracle (Windows 95/98 in QEMU or 86Box with Intel's codec) needs a Windows image from the owner (M10) |
| R5 | Runtime text/edit boxes need font metrics matching GDI | TextHolder text is fully covered by the stored glyphs. EditBox input needs glyphs rendered at run time (D6): with the real fonts 97.9 % of the stored glyphs' widths and 47.8 % of their bitmaps match (the rest differ by single pixels: FreeType is not Microsoft's rasteriser); with Liberation, Arial/Times widths match. SynchroText draws its text from a `LOGFONTA` at run time: identical to Wine on 15E1 with the real Arial. Open: the packages bundle Liberation 2.1.5, which has no Sans Narrow, so without Arial Narrow installed those glyphs are not drawn (M10) |
| R6 | The ISO may be a remaster missing tracks or files | Retired: every reference resolves (M2), all 250 pages run (survey), no CD audio is used |
| R7 | Large media (484 MB BDF) | Desktop only (D1): files are read whole into memory on demand, the image is never loaded whole |
| R8 | The port has run on Windows only under Wine; fullscreen has not been seen on a real desktop | The Windows CI job starts the packaged `wsm.exe`; a person plays both platforms (M10) |
| R9 | Task pages not played: a page-specific script path (an answer check, a points update) may differ | M9: a scenario per mechanic and a full playthrough against Wine |

## 6. Immediate next steps
1. M10.1: a person plays the release packages on Linux and real Windows.
2. M10.3: decide the Arial Narrow fallback (bundle a Liberation Sans Narrow from an earlier release,
   or fall back to Liberation Sans).

Not planned unless decided otherwise: `docs/INVENTORY.md` and `CLAUDE.md` (§10 Toolbox) — the
inventory lives in §1 and `docs/manifest.tsv`, the toolbox in RE_NOTES.md and `tools/check.sh`.
History of the steps so far: the milestone sections above and `git log`.
