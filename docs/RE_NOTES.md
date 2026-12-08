# Reverse-engineering notes

Evidence labels as in [PORTING_PLAN.md](PORTING_PLAN.md): **[data]**, **[code `addr`]**, **[obs]**,
**[guess]**. Addresses are virtual addresses in `WSMatem.exe` (PE, image base 0x00400000).

## Reproducing the analysis from the disc image

```bash
python3 -I tools/manifest.py YDP_WS_MAT.iso > docs/manifest.tsv
```
```bash
tools/extract.sh
```
```bash
tools/wine/oracle_data.sh
```
```bash
tools/wine/setup.sh
```
```bash
tools/wine/run.sh 110 +file
```
```bash
cmake -S . -B build -G Ninja && cmake --build build
```
```bash
tools/check.sh
```

- `extract.sh`: disc → `work/iso/` (7-Zip, `DIRECTX/` skipped); installer payload → `work/install/Group1..4/`
  via `tools/is3extract.py` (own InstallShield 3 + PKWARE DCL reader; every file's size and compressed
  length are checked).
- Ghidra project: `ghidra/wsmatem.gpr` (git-ignored). Recreate: import `work/install/Group1/WSMatem.exe`
  with the default PE loader (**not** with an explicit language, which selects the raw-binary loader),
  then auto-analyse. Ghidra names the MFC42 ordinal imports from its bundled `mfc42.exports`.
- `run.sh SECONDS [WINEDEBUG]`: Xvfb `:77` 800×600×24, Wine virtual desktop 640×480, screenshot every
  2 s into `shots/`, Wine log in `traces/run.log` (all git-ignored).

## Installer payload (`_SETUP.1`, InstallShield 3.00) **[data]**

| Group | Destination | Files |
|---|---|---|
| Group1 | program dir | `WSMatem.exe` (274 944 B, 1998-03-17, SHA-256 `b842d67f…a235`), `Przeczytaj.doc` |
| Group2 | system dir | `MFC42.DLL`, `MSVCRT.DLL`, `OLEAUT32.DLL`, `wing32.dll` |
| Group3 | Windows dir **[guess, consistent with code]** | `WSMatem.INI` (`[FONT] name=Times New Roman size=98`, `[DEBUG]` window flags) |
| Group4 | program dir | 20 ActiveX component DLLs + `REGISTER.BAT` (`regsvr32 /s /c` each) + `REGSVR32.EXE` |

Component DLLs: `AudioHolder`, `BitmapHolder`, `ColorFill`, `EditBox`, `FontControl`, `HotSpotHolder`,
`MultiBmp`, `Panorama`, `PanoramaHolder`, `Puzzle`, `Recorder`, `RegionHolder`, `SetColor`, `Sound`,
`SpriteHolder`, `SynchroText`, `TextHolder`, `TransparentVideoHolder`, `VideoHolder`,
`VirtualRealityHolder`. All MSVC + MFC 4.2. Notable imports: `Sound`/`SynchroText` → MSACM32 + WINMM
(compressed audio), `TransparentVideoHolder` → AVIFIL32 + WINMM, `VideoHolder` → MSVFW32 (MCI AVI),
`Recorder` → WINMM. **The component behaviour (sprites, hotspots, transparent video, text) lives in these
DLLs, not in the EXE** — they are analysis targets too.

Readme (`Przeczytaj.doc`, Word 95, CP1250): troubleshooting only — jerky mouse → reinstall DirectX /
display driver; no sound → install Windows "audio compression" (ACM codecs); stuttering sound → disable
the MIDI controller. Confirms that some sounds need ACM decoding **[data]**.

## WSMatem.exe

- Version resource **[data]**: "GraphBoard Application" 1.0.0.1, original name `GRAPHBRD.EXE`,
  "©Young Digital Poland, ©Jaroslaw Kowalewski 1997" — a generic engine renamed for this title.
- Identity: MFC "GraphBoard" document/view app (`CGraphBrdDoc`, `CGraphBrdView`), i.e. the **authoring
  tool and the player in one EXE**: page/group/project editors, script editor ("Script code", "Global
  variables"), "Variables list" and "Debug output window" are created at start-up and hidden **[obs:
  window list under Wine]** **[data: strings]**.
- Imports **[data]**: DSOUND (`DirectSoundCreate`), WING32 (4 functions), GDI palette functions incl.
  `AnimatePalette`, `CreateHalftonePalette`; MSVCRT `rand`/`srand`/`time`, `atof`; ole32 `CoCreateInstance`,
  `CLSIDFromString`; ADVAPI32 registry enumeration; USER32 `SetTimer`, `ClipCursor`, `ShowCursor`,
  `GetAsyncKeyState`. 415 MFC42 imports by ordinal.
- Script interpreter works on **source text** at load time: messages "Precompiler error: %s in line:%d",
  "Global var error: %s in line:%d", "Syntax error : missing ';'", "Variable name redefinition (global)",
  "Unknown function in class CVarStore", "Illegal break/continue", "Too many switches" **[data: strings]**.

### Start-up and data directory

- `FUN_004082d0` **[code 0x4082d0]** reads the MFC profile `WSMatem.INI` (Windows dir):
  `[FONT] size` (default 100) → applied to two objects; `[DEBUG] variables*, output*` → position/show the
  debug windows; then, only while `this+0xe4 == 0`, `[SOURCE_DIRECTORY] dir` (default empty) → if
  non-empty becomes the data directory `this+0x1ec`, with `\` appended if missing. Otherwise the data
  directory is the EXE's folder **[obs: Wine trace opens `C:\WSMatem\Start.prj`]**.
- `FUN_00405ee0` **[code 0x405ee0]**: `OpenProject(<dir>Start.prj)` (`FUN_00408520`).
  - fails → authoring mode (editor dialogs created).
  - succeeds → `this+0xe4 = 1` (player mode), open the first page `<dir><first page>`
    (`FUN_004078b0`); if that fails: message "Insert CD ROM" and `WM_CLOSE`.
- CD check in the start-up code **[code 0x40b916–0x40b9be]**: opens `<dir>DirS.exe` read-only; failure →
  "Insert CD ROM" and quit. `DATA/DIRS.EXE` (a Win16 MFC program) is therefore only a **marker file**;
  nothing executes it **[obs: no process start in trace]**. The code around it also compares two
  `GetTickCount` values and posts `WM_CLOSE` if more than 4 ms passed **[code 0x40b90e–0x40b978]** —
  an anti-debugging timer (dropped in the port).
- Second copy-protection check **[code 0x40ba0d-0x40ba7d]**: opens `<dir>Page7a.bdf` (string at
  0x439480) and compares its length (`CFile::GetLength`) with the opened `DirS.exe`; a mismatch posts
  `WM_CLOSE`. `DATA/PAGE7A.BDF` is a byte-identical copy of `DATA/DIRS.EXE` (SHA-256 `12402370…e17b`)
  and no page or project references it **[data]** — it is not a page. Dropped in the port.
  Under Wine this shows as one open of `Page7a.bdf` and three of `DIRS.EXE` at start **[obs]**.

### Page loading (BDF) — summary, full spec in [formats/bdf.md](formats/bdf.md)

- `CGraphBrdDoc::Serialize` **[code 0x4067c0]** (vtable 0x4335e0, constructor 0x405840): header,
  palette, background DIB, then `Serialize` of three members — doc+0xa4 component list
  **[code 0x4257b0]** (class constructed at 0x4246d0, vtable 0x4343c8), doc+0x9c script editor
  **[code 0x422e50]** (constructor 0x421750, vtable 0x433f28), doc+0xb4 script/variable store
  **[code 0x41aa10]** (constructor 0x40fc90, vtable 0x433c38) — then `COleDocument::Serialize`.
- Components are created with `CoCreateInstance(clsid)` **[code 0x424ce0]** ("This is not board
  component" on failure); the wrapper (0x114 bytes, constructor 0x428d90, vtable 0x4347c8) serialises
  the event/method tables **[code 0x42b620]** and then calls the component's own `Serialize` through
  the interface `{96209A61-C39B-11CF-A5EF-000080804848}` (vtable +0x44).
- Each component DLL's `Serialize` is reached only through vtables, so Ghidra's auto-analysis leaves
  several of them undefined. Recreate by importing the DLL (default PE loader), auto-analysing, then
  `create_function` (with clearing) at: TransparentVideoHolder 0x10006e60, VirtualRealityHolder
  0x1000fe20, AudioHolder 0x100021a0; in WSMatem.exe 0x41aa10 (store) and 0x4257b0 (component list,
  readable as disassembly). Others are found via xrefs to `CArchive::FillBuffer`/`Read`.
- TextHolder and EditBox each own a FontControl instance (created internally, "Can't find
  FontControl component"), serialised after their own data; its fonts are stored pre-rendered.

### Observed run (Wine, `tools/wine/run.sh 110 +file`) **[obs]**

`Start.prj` → `page1.bdf` → `V1.avi` plays → `TheEnd` → `Page2.bdf` → `V2.avi` → `Page3.bdf` +
`grcurs.grp` → player-name screen (edit box with caret, character portrait, traffic light), drawn in
the 640×480 top-left of the desktop, no window frame. This matches the `PAGE1` script decoded from data.

## M3 findings (script interpreter) — details in [script.md](script.md)

- The interpreter walks the source text; object at doc+0xb4 (class constructed at 0x40fc90) holds
  the script cursor (+0x5c = end), error text (+0x70), variable stack (+0x78, count +0x1018), switch
  tables (+0x1020, count +0x11b0), user functions (+0x11b4/+0x1344, count +0x14d4), handler offsets
  (+0x30…+0x58), in-switch/in-loop counters (+0x14d8/+0x14dc), stop flag (+0x68).
- Traced: token reader 0x417380, comment skip 0x4107e0, table match 0x4101f0, paren skip 0x412bb0,
  precompiler 0x425fd0 (passes 0x4266b0, 0x426150, 0x427130 with 0x426eb0, 0x427a80), expression
  evaluator 0x41b2b0, statement executor 0x417560, `if` 0x4190d0, `while` 0x418b60, `switch` 0x4182d0.
- Traced in M3 part 2: declarations 0x418070/0x4168d0, variable statements 0x4132a0, assignment
  0x41a510/0x41d510 and conversion 0x41e8f0, operands 0x41c720, string literals 0x412df0, user calls
  0x410260 → 0x4161a0/0x4161f0, built-ins 0x411500, component calls 0x419910, variable members
  0x4137c0 (CString 0x414950, CRect 0x415010, CVarStorage 0x414010), project load 0x427e70,
  `OnOpenPage` 0x41a550, `OnTimer` 0x410890.
- Component names in statements are matched exactly (length + `strncmp`, 0x417560 `.` branch), unlike
  methods and user functions (prefix match). Group components are stored as `Group.<name>` [data].
- A negative array index is not checked anywhere; the original then uses memory before the element
  table or the table itself as the object (undefined; the port reports an error).
- Events (script.md §5e): view message map at 0x4337f8 (`WM_TIMER` 0x40ccc0, buttons 0x40d8b0 /
  0x40da50 / 0x40df10, double click 0x40d610, mouse move 0x40db40, keys 0x40ed60 / 0x40f000,
  `WM_CHAR` 0x40eec0); page-event wrappers 0x410890…0x411300 (+ `OnMouseMoveStart` 0x410900, missed by
  auto-analysis); component event sink 0x42a850 with 50 stubs. `OnRButtonDown` is never dispatched.
  `OnKeyDown` fires on auto-repeat and at key release, not on the first press.
- Groups (script.md §6): `LoadGroup` 0x412750 skips a group whose `CFile::GetFileName` equals the
  argument (case-sensitive), else reloads via 0x408710 and re-runs the precompiler 0x425fd0; the
  group survives page changes (0x407c10); `CloseGroup` is deferred to `WM_TIMER` (0x40a980).
  Precompiler pass 1 binds `Group.X.Event` against group components named `Group.X` (0x4268c0).
- Comparison helpers (script.md §6): unsigned if either side is unsigned; a `BOOL` right operand
  reduces the left operand to its sign-extended low byte. Ghidra's decompilation of the `==` helper
  0x420830 shows float comparisons that the instructions do not do — read the jump tables.
- View/engine (engine.md): housekeeping timer id 1 / 100 ms set in the view's `OnCreate`
  [0x40c17b]; script timer id 5 [0x40eb30]; `FadeScreen` 0x40eaf0 → palette fade 0x40e230 (blocking,
  calibrated with `GetTickCount`) or dissolves 0x40e890 (`rand()` per block); `SetCursor` 0x40eba0
  (software cursor from the group's list). VideoHolder.dll plays through `MCIWndCreateA` (style
  0x80001f0a) with a subclassed WndProc 0x10003470 (L/R button → `MouseClickOn`).
- Components (components.md): the host interface of every component DLL (draw +0x24, tick +0x74
  from the idle loop 0x40550d, hover +0x54/+0x58, buttons +0x48/+0x4c); dual-interface methods
  follow the descriptor order after the 7 IDispatch slots (dispatch ids 0x60020000+k). Many
  vtable targets in the component DLLs were not functions in Ghidra's analysis — define them by
  hand from the vtables (SpriteHolder host table 0x1000edf8, dual 0x1000eda0; BitmapHolder
  0x10009210, dual 0x100091d8).
- M5 part 2 (components.md): HotSpotHolder host table 0x100079c8; AudioHolder 0x10007338 (play
  0x10002790, release/EndPlaySound 0x10002cb0, 100 ms poll 0x10002da0); TransparentVideoHolder
  0x100100a8; view host callbacks 0x433b98 (+0x0c invalidate, +0x10 hit test 0x40cfb0, +0x38
  release hover 0x40d3e0); CVarStorage backend 0x42bf90…0x42c9f0 (markers `[SectionOpen]`,
  `[SectionClose]`).
- EditBox / FontControl (components.md): EditBox host table 0x1000f778, methods 0x1000f740; markup
  walkers 0x10004580 (SetFocus), 0x10004b80 (hit test), 0x10002c00 (draw), segment take-over
  0x10004430, keys 0x100062a0, caret timer window 0x10008ec0 → 0x10006260 (SetTimer 200 at
  0x10002432). FontControl draw character 0x10003af0 renders missing glyphs with GDI
  (0x10001c00); blits 0x10008600. `WM_CHAR` handler of the view 0x40eec0 (component pass +0x64).
  Many vtable targets were not functions in Ghidra; objdump -d -M intel of the DLL reads them
  linearly (jump tables after functions need the byte table decoded by hand).
- TextHolder (components.md): host table 0x10011eb8, methods 0x10011e64; drawing is FontControl's
  +0x40 0x10002d00 (measure +0x3c 0x10002c10). The oracle can start at any page:
  `WSM_FIRST_PAGE=NAME tools/wine/run.sh` swaps in a START.PRJ copy with another first page.
- MultiBmp / RegionHolder (components.md): host tables 0x10007910 / 0x10009540 (each component's
  host table holds Serialize at +0x44: a quick way to find it); RegionHolder's methods 0x1000951c,
  line drawing 0x10006ea0. Sound.dll's loop flag is record +0x04 (0x10002ec0).
- `WSM_TRACE_EVENTS=1` makes the engine log every component event with the clock.
- The constructor of the script object calls `srand(time(0))` **[guess: MSVCRT imports at
  0x43d100/0x43d0fc, to be confirmed with the `Random` built-in]**.

## Known differences of the Wine oracle (mask, never reproduce)

| # | Difference | Cause / handling |
|---|---|---|
| W1 | Wine has no Indeo 3 VfW codec → MCI fails on `V*.AVI` ("undetectable problem in loading the specified device driver") and `PAGE1` never ends | `oracle_data.sh` re-encodes the AVIs (uncompressed, same frame count/rate/audio) for the oracle only. Video pixels on the oracle are not a reference |
| W2 | Intro videos play (their end events fire) but are not visible; `VideoHolder`'s "Video parent Wnd" is 1×1 | Not investigated yet. Clicks during the video are not delivered, so "click to skip" can't be tested in Wine |
| W3 | On an 8-bit (PseudoColor) Xvfb screen the program stalls before loading any component | Harness uses a 24-bit screen; Wine emulates the palette. Palette fades (`AnimatePalette`) under emulation still to be checked |
| W4 | The title expects a 640×480 desktop (full-screen borderless window) | `run.sh` uses a 640×480 Wine virtual desktop |
| W5 | Wine centres the pointer when its desktop opens; occasionally a run shows only the empty desktop (one page in 251) | `pagepass.py` parks the pointer again after launch and the report flags one-colour shots for a retake |

## Page pass (M8, 2026-12-07) — `tools/wine/pagepass.py`

Every page opened cold in Wine (`WSM_FIRST_PAGE`) and in the port, shots at 3, 5, 8 and 12 s, each
compared with the port's frames (every 50 ms) within −3…+4 s, then each region still differing on
its own (independent animations start in a phase set by Wine's loading time). Result: **241 of 250
pages identical at every shot**; the other 9 are movie pages (W1), and `PAGE7A.BDF` is not a page.
Found and fixed on the way:
- `Random()`: the original seeds `rand()` with `time(NULL)` [0x40fd45]; seeding the port with Wine's
  launch time + 0–2 s reproduces its random videos and tasks (about 180 task pages differed before).
  The interactive player now seeds with `time(NULL)` too.
- Pages smaller than the window (the 638×478 `14_3_4_*`) are centred, borders black (engine.md).
- A pointer that rests without moving hovers nothing: `--rest` (PAGE13's edge hotspot).
- The EditBox caret is clipped to its box (`14_9_3_2`, components.md).

## Named screens with input (M8, 2026-12-07) — `tools/wine/scenario.py`

Eight scenarios (`tools/wine/scenarios/*.scn`: clicks, drags, typing, shots, at times counted from
the moment the page first shows) played on the original under Wine with xdotool and on the port.
Every Wine action is logged with the time it really ran and replayed on the port's virtual clock at
the same offset from the page's first frame; shots are matched as in the page pass (whole frame
within ±1.5 s, regions still differing within −3…+4 s). Covered: a task solved to the next task by
dragging (`sets_solve`, 13 stones), by typing (`edit_solve`, a wrong answer, Backspace, two right
answers) and by clicking text (`text_click`, six comparisons and a wrong one); dot-to-dot clicks
with a wrong dot (`dots_click`); wrong and right drags, help and a face to another task
(`sets_drag`); the helper robot (`robot_help`); the vehicle back to the town (`vehicle_exit`); the
name typed on PAGE3, PAGE5's highlights and the desk (`name_menu`). Result: **8 of 8 identical at
every shot**; no port change was needed. Observations:
- The original draws its own cursors (`SetCursor` n ≥ 0) into the frame like the port, so the
  pointer is compared too.
- Fade intermediate frames differ (engine.md §Fades: the original's step count is calibrated per
  machine; under Wine a 1000 ms fade-out was 84 % done 0.5 s in): no shot is taken mid-fade.
- Typed text drawn with run-time glyphs differs by a pixel in places (R5: FreeType, not GDI): the
  name field on PAGE3 is masked in its one shot; the typed digits on `14_8_2_2` (Arial) matched.
- xdotool needs key names for symbols (`equal`, `minus`…), not the characters.

### User data across a session (2026-12-07)

Three more scenarios start from a chosen user data file (`state`) and close the program
(`close`: Alt+F4 under Wine, `--quit` in the port); the file each side leaves is compared byte for
byte, as it now is for every scenario. `save_new_user` (no file: "Ala" logs in, the program is
closed), `save_relogin` (from that file: a second player "Ola"), `save_progress` (Ala logs in,
desk → computer → town 6 → stop 1, the comparison task solved, 14_6_1_2, closed). Result: **11 of
11 identical at every shot and in the file**. Found and fixed:
- Closing the program runs the project's close page (`CLOSE.BDF`, START.PRJ doc+0x1f4) from
  `OnCloseDocument` [0x4091e0]; its `OnOpenPage` saves the player's data. The port did not, so
  progress since the last visit to PAGE5's exit was lost when the window was closed
  (`engine_quit`, engine.md §Closing). Wine's `save_progress` file has `taskPoints[100]` only
  through this path.
- `SaveVar` replacing a record with one of another size leaves 8 extra bytes at the end of the
  file (the original's length arithmetic, components.md §CVarStorage).
- The names PAGE3 shows from the file are drawn with run-time glyphs like typed text (R5): masked.

### Printing, more scenarios, pointer, timers, sound, fades (2026-12-07)

- **Printing** (engine.md §Printing): `PrintBuffer(595,842)` prints the whole A4 diploma (the
  decompiler hid the second argument: the disassembly at 0x412429/0x412491 passes it). The port
  saves the same 595 × 842 picture as a PNG. Under Wine the print dialog opens with the machine's
  printer: the scenario closes it with Escape (a Wine-only key), never OK.
- **Scenarios** (18 now, all identical to Wine in screens and user data): `print_diploma`,
  `mask_solve` (balls on plates, masked typing), `stone_click` (sprite clicks), `exit_game` (the
  room's exit: no, then yes, KONIEC, `Exit()`), `museum` (PAGE13 and an exhibit's read-aloud page),
  `faces_rename` (portrait arrows, a renamed player's section deleted), `cursor_rate`. A prepared
  user data file with everything done (`all_done.xxx`) opens the diploma and the full museum.
- **Found**: BitmapHolder had no mouse input in the port (components.md §BitmapHolder, with the
  DLL's x = 1 quirk); the fade order (below); a `CVarStorage` left open is not written when it goes
  away (the port wrote it: the guessed destructor does not exist, components.md §CVarStorage).
- **Pointer rate**: the animated cursor matches Wine frame for frame; Wine's 100 ms timer runs at
  ≈101.3 ms. **Timer granularity**: decided not to model Windows 95's 55 ms ticks (engine.md
  §Timers).
- **Sound**: Wine's audio cannot be captured at its real pace without a virtual sink in the
  desktop's sound server (an ALSA null device has no clock: DirectSound drained 3.5× too fast, which
  would change the game). Instead the sound starts are compared with Wine's DirectSound trace
  (`SCN_TRACE=+timestamp,+dsound`, `tools/wine/sound_events.py`): 154 of 155 starts match in order,
  kind and size (components.md §Sounds). Note: the oracle runs play through the desktop's sound.
- **Fades**: the palette fade composes the page at the call and blocks the handler; the port now
  keeps that frame and moves its clock to the fade's end, so the statements after the fade (the
  planet-landing video on `PAGE8M*`, sounds, timers) start after it (engine.md §Fades).

### Task scenarios by input kind (M9.2, 2026-12-08)

Seven scenarios for input kinds no scenario had used (docs/tasks.md): digit keys counting bird
calls (`keys_count`, 14_5_3_2), digit-key writing with clicks on sprites and a video (`keys_write`,
14_4_2_2), a hotspot number board (`hotspot_board`, 14_6_4_1), sets drawn free-hand (`region_sets`,
14_1_1_2, the new `path` step), crates on a BitmapHolder (`bitmap_crates`, 14_1_2_1), figures
dragged into trams and spoken questions answered with keys (`keys_tram`, 14_5_4_2), holes clicked
shut and a division typed (`type_holes`, 14_A_2_1, its numbers drawn with `Random`). Found and fixed:
- **Headless input times were truncated**: `wsm --headless` turned `--click/--drag/--type/--key/
  --move S` into milliseconds by truncation and matched them exactly against its 10 ms steps, so a
  time such as 32.01 (32009.99… ms) never came and the action was silently dropped. Times are now
  rounded to the step. The 18 earlier scenarios were still identical after the fix.
- **TransparentVideoHolder had no mouse events** in the port (components.md
  §TransparentVideoHolder, traced at 0x10007640/0x10007860/0x100078c0/0x10007c30): the video on
  14_4_2_2 took neither hover nor click; 12 task pages handle them.
- **Wine handles a press before a move sent with it**: xdotool's `mousemove` and `mousedown` in
  one go reach the program as the press first. With a sprite the button up's handler sets the last
  cursor and hides it; a BitmapHolder item gets no button up, so `MouseMoveIn` (cursor 1) after
  `MouseClickOnDown` (cursor 2) left the other cursor. Checked by moving the pointer first (then
  identical). Scenarios now move the pointer, wait PRESS_DELAY (0.3 s; 0.1 s was not always
  enough), then press, on both sides, as a user's pointer is over the item before the press.
- **Seeds**: Wine runs now trace MSVCRT `srand` (relay limited by the prefix's `RelayInclude`):
  the call at 0x40fd55 got launch time + 4 and + 5 seconds on several runs, the edge of or outside
  the seeds the port used to try. The port now uses the traced seed. A `type` step can carry
  `{VARIABLE}`: during the Wine run the port, with that seed and the actions so far, prints the
  page's variable (`wsm --var`), so a task whose numbers `Random` drew is answered correctly.
- **Wine's timer drift shows on pages that re-draw at random on a timer**: 14_1_2_1 picks the
  blinking part again every two timer ticks until one is placed; with Wine's ≈1.3 % slow timer the
  picks fall at other moments than the port's after 20–30 s, and the same click meets another part.
  The scenario clicks its three crates in one quick round right after the start.
- **Open**: on 14_1_2_1, once a part has landed the original shows cursor 1 over a crate within
  seconds, while the port keeps the cursor the last handler set; no handler that sets cursor 1
  runs in the port then. The scenario moves the pointer off the crates after its clicks.
- **Greetings drawn at random**: every task page starts with the counter character's greeting,
  whose video `Random` picks (3 or 4, of different lengths), and the game starts when it ends. With
  the traced seed the port took the other greeting than the seed the old search had picked, so key
  times written for one greeting missed the other's answer window. Clicking the counter character
  stops the greeting and starts the game at once (`keys_count`, `type_holes` do so at 5 s). The
  relay trace now also logs `msvcrt.rand`: on 14_5_3_2 only the script's `Random` calls it, with the
  values MSVCRT's generator gives for the seed.
- On 14_5_3_2 Wine's second sequence of bird calls (17 calls, each ended by `EndPlaySound` on the
  100 ms poll and a 500 ms timer) was still calling at 53.5 s, 3.5 s after the port's had ended;
  the shots before and after match, the shot in between was dropped.
- `wsm --headless --until S` was truncated like the input times (32.01 → 32009 ms), so a `--var`
  at the last moment never printed; rounded too.
- `region_sets` once differed by 9 pixels at a corner of a drawn loop (probably Wine merging
  pointer motion, so the polyline lost a point); identical on the later runs.

**Second round (same day)**: ten scenarios for the one-off input combinations (tasks.md):
`video_hotspot` (14_1_3_2), `video_bitmap` (14_1_3_3), `keys_finger` (14_4_2_0), `clock_tools`
(14_4_3_2), `candles_color` (14_3_2_3), `keys_figures` (14_5_2_1), `keys_fruit` (14_5_1_2),
`video_magic` (14_9_1_3), `coins_pay` (14_A_4_1), `drag_seeds` (14_4_4_2). Six were identical on
their first Wine run; then all ten. Found:
- **`when {VARIABLE}OPN STEP`** (new harness step): which fruits, figures or coins to click and how
  many spells to cast depend on what `Random` drew; the condition is read from the port during the
  Wine run like `{VARIABLE}` (a port run to 25 s takes 0.1 s), a step not taken is not logged, so
  the port skips it too. `{NAME[VAR].field}` indexes by another variable. `preview` takes
  `SCN_SEED` and prints `SCN_VARS` at each shot; each random scenario was checked with four seeds.
- **`Bitmap_Holder.GetPixel`** was not ported (components.md §BitmapHolder, 0x10002ca0): the
  dials of 14_4_3_2 and 14_4_4_2 are invisible number maps read with it in `OnLButtonDown`.
- **Sprite hit test, bottom edge**: the test includes the row y = top + height, where the pixel
  read [0x100072aa] falls one row before the strip, normally not the transparent colour. Under
  Wine, a press on a seed of 14_4_4_2 four pixels into it went to the seed lying 7 pixels above
  (its bottom edge row), and the seed meant stayed in the sack, so the dial never came. The port
  read nothing there; it now reads the same byte. The 25 earlier scenarios were still identical.
- **Animated cursor phase**: the default cursor (0) cycles its frames on every `WM_TIMER`, and
  `SetCursor` restarts it at frame 0 (+0x88, as the port). The phase of Wine's 100 ms timer
  against a click is not reproducible, so a shot of the pointer while a video also changes the
  frame can differ by one cursor frame (416 pixels, `video_hotspot` at the pick-up videos); with
  a still screen another port frame matches. Such shots are taken after the video.
- 14_4_2_0's lantern answers only after `podanoCyfre`, which no script sets: it never reacts.

### More task pages (M9.3, 2026-12-08)

27 scenarios: town 7 (`add_treasure`, `add_bugs`, `add_crate`, `oars_boat`, `bricks_wall`), drag
games (`tools_crates`, `table_pairs`, `shelf_rows`, `flower_beds`, `trams_twenty`, `balance_pans`,
`pencils_shelf`), clicks (`party_guests`, `trays_keypad`, `chameleon_keypad`, `cake_machine`,
`conveyor_pick`), typing in towns 8–A (`mult_bombs`, `div_roses`, `div_barrels`, `mult_books`,
`mult_rockets`, `mult_balls`, `sacks_sum`) and typing with dragging (`fence_pieces`,
`pizza_plates`, `blocks_row`). 50 of 73 units are now played, all identical to Wine. Found:
- **`CString.Format` and `*` widths**: 14_8_4_2 builds its masks with `"[1%*s][0/l%d %s]"`; the
  port's formatter did not know `*` (nor widths on `%s`), so text and mask came out the same,
  `TextEqalMask` fired on `SetMask`, and the sums advanced with nothing typed. Under Wine
  (`sacks_sum` first run without input) the page waits. The `*` takes the next argument, as in
  `vsprintf`; it is the only use on the disc (script.md §CString).
- **Moving targets** (harness): a click or drag coordinate may be `{@Sprite_Holder.N.x+12}`, the
  sprite's place read from the port at the moment of the press (`wsm --var @NAME.ID.x|y|v`). Under
  Wine the step runs LOOKAHEAD (0.5 s) after its values are read, the preview does the same; the
  conditions of all `when` steps at one moment are read in one port run; `when` nests; `{…}` adds,
  subtracts and multiplies; `{mask:maska}` is what an EditBox mask's last field expects. Falling
  bricks, a parade of guests and a conveyor are played this way; their speeds are fixed, only
  places are random, so each catch is scheduled when its target is on screen. xdotool blocks for
  a whole drag, so catches are spaced at least LOOKAHEAD + the drag apart (8-step drags).
- **Hotspots over sprites**: on 14_2_2_1 hotspots on a higher level cover the conveyor above
  y 169 and below 233, so an item is clickable only in between (the port agrees with Wine).
- **Open — the caret's last row**: on 14_9_3_1 and 14_9_4_1 Wine draws the caret down to its
  rectangle's bottom (one row below the EditBox), while the page pass on 14_9_3_2 (same box) saw it
  clipped to the box, as the port does. Probably the host's repaints of the box region decide
  which wins; the two scenarios leave that row out of the comparison.
- **Open — sprite frames during videos**: on 14_2_2_1 the hatched box (Sprite 24, 13 frames of
  80 ms, then hidden) was still mid-animation under Wine 3 s into the end video, finished in the
  port. The tick advances one frame per idle-loop call, so a slow idle loop while a video decodes
  under Wine stretches the animation. The scenario takes no shots during videos.
- 14_A_3_1: a shot during the fade between problems differed (mid-fade frames are left out, R4);
  moved after it.
- `tools/tasks.py` counted `Random` only in a page's own handlers; OnOpenPage and OnTimer draw too
  (14_7_1's sums): 45 units, not 39.

### The last 23 units and the playthrough (M9.3, M9.4, 2026-12-08)

23 scenarios for the units M9.3 had left (`flash_items`, `melons_figures`, `compare_signs`,
`sacks_board`, `animals_count`, `windows_count`, `harvester_count`, `beads_money`, `numbers_shelf`,
`window_items`, `snails_caves`, `steps_count`, `apples_sums`, `shop_change`, `signs_boards`,
`calc_race`, `ball_machine`, `cards_wheel`, `lifts_floors`, `organ_count`, `fish_nets`,
`pipes_build`, `wagons_division`): all 73 units are played, all identical to Wine. Found:
- **Sprite hit points** (harness): leaves that flutter (12 frames, no pixel opaque in all) and
  fish are pressed at `{@Sprite_Holder.N.hx|hy}`, a point opaque in the frame at the press and
  the frames next to it (`wsm --var`, `sprite_hit_point`).
- **The caret's last rows** (open, see above): four more EditBox pages (14_8_1_1, 14_8_4_4,
  14_9_3_1, 14_9_4_1) show Wine drawing the caret one or two rows below its box, while the page
  pass on 14_9_3_2 saw it clipped; without the box clip the port matched the first and lost the
  second. Under Wine it depends on repaints; the port keeps the clip, the scenarios leave those
  rows out (several `mask` lines per scenario now).
- **Random on every tick**: 14_2_4_0 draws on each timer tick and the greetings draw on their
  video ends (real time); with Wine's slower timer the draws interleave otherwise after ~17 s, so
  the scenario keeps to the first 16 s (two of four items), as `bitmap_crates`.
- **A script fault in the original's 14_5_6_2**: the question starts while the last stacks still
  ride in; an answer then ends the only sequence and the next tick's `DajElement` indexes
  `sekwencje[1]` of one — a script fault, after which the program quits. The port does the same;
  the scenario answers after the unloading, as a child normally would.
- **14_5_2_2's first window is always 14**: `index = 13;Random( 0, 20 );` throws the draw away.
- **Hotspots over sprites, text over its glyphs**: the sign texts of 14_6_3_2 lie below their
  glyphs (Text_Holder items 1-3, 411-460), the answer circle (text 0) covers the glyphs.

**Playthrough** (`play_01_town1` … `play_14_exit`): a chain of Wine sessions, each from the user
data file the previous one left (`state NAME`), from the new player of `save_new_user`: ten
sessions through the desk and the computer to a stop in each town (the stop buttons sit round
each town's button, differently per town) and its task solved in every round (the race and the
coins rebuilt from `calc_race`/`coins_pay` with each round's steps gated on biezaceDzialanie);
then a prepared file with all but one task done (`tools/storage.py set`), the last task, the
score board with the diploma and printing, the museum and the exit. Two things the prepared file
needs: PAGE5A shows page16 (a town's celebration) for every finished town not yet marked
`odwiedzoneMiasta` 2, one after another (~27 s each), before the computer opens, so the file
marks them as seen; and taskPoints are indexed by currentTask − 1. All 14 sessions identical to
Wine at every shot and in every file (two shots of session 2 leave out the conveyor's box during the
end video, the lag above).

### Black desk after a town (2026-12-08, reported by the owner)

Back from a town's walk (the vehicle, PAGE10M*) or after a town's celebration (page16) the desk
(PAGE5A) stayed black in the port. Both fade out (`FadeScreen(0,…)`), then load PAGE5A, whose
OnOpenPage does not fade in; the port kept a fade-out's black until the next fade-in. Under Wine
the desk shows: opening a page brings its palette and ends the black. Fixed (engine.md §Fades);
scenarios `town_return` (desk → globe → town 1 → its vehicle) and `town_done` (town 6 just
finished: the celebration and back), identical to Wine. No earlier scenario went that way: the
playthrough reaches the towns' tasks through the computer, and its sessions close the program.

### Black screen after a skipped flight (2026-12-08, reported by the owner)

PAGE7 (the rocket) → a town → PAGE8 (the flight movie): a click on the movie left the port on a
black PAGE8 for good. PAGE8's `MouseClickOn` only calls `Video_Holder.Stop()` and its `TheEnd`
loads the town; the port's `Stop` ended the movie without `TheEnd`. In VideoHolder.dll `Stop`
[0x10003b00] sends `MCI_STOP` and the stopped-mode notification [0x10001120 → 0x10003b90] fires
`TheEnd`, as at a movie's end. Fixed (engine.md §Movies); the same skip on PAGE9 (the flight back)
and PAGE11 (to a panorama) was stuck too. No scenario: Wine does not deliver clicks to the MCI
window (W2); checked headless on all ten towns' route and PAGE9, PAGE11, PAGE12, PAGE7-5.

### Distorted sound on page16 (2026-12-08, reported by the owner)

The celebration's music and speech came out clipped to a buzz: two thirds of the samples at full
scale. Its video soundtrack (as the robot's talking loop and PAGE5C's videos, 25 on the disc) is
all 0x80 bytes, a constant −32640 as 16-bit samples, and the port played it at full volume.
`Play(i, -10000)`'s second argument is the soundtrack's DirectSound volume [TransparentVideoHolder
0x10009730 → `SetVolume`], so the original never hears it. Fixed (components.md
§TransparentVideoHolder); page16 now clips 4 samples (peaks of the speech itself). The pages
where the robot talks over a sound had the same distortion. Audio is not compared with Wine (only
the sound starts, `tools/wine/sound_events.py`), so no scenario caught it.

### Sounds late after printing (2026-12-08, reported by the owner)

After the diploma was printed, the radio on PAGE5A switched stations a fraction of a second to
seconds after the click. The port's print shows a message box ("Dyplom zapisano…") that blocks the
player; the engine's mixer runs on the clock, so on return it mixed the seconds missed and queued
them behind the device, and every later sound played that much late (4.2 s after a 4 s stall in
a test with a main-thread sleep). Fixed in the front end (components.md §Sounds): after the same
stall the queue is back at its steady level (45–90 ms, as before the stall) within 2 s. Only the windowed player is affected;
headless runs and the Wine comparisons do not use the device.

## Viewer check against the original (M1, M2)

`build/wsm-view --shot out.bmp YDP_WS_MAT.iso PAGE3.BDF` compared with the Wine screenshot of the
player-name screen (`run.sh 110`, top-left 640×480), exact RGB comparison **[obs]**:

| Render | Differing pixels | Where |
|---|---|---|
| background DIB only (M1) | 68 521 (22.3 %) | all inside areas where components draw |
| + visible sprites (M2) | 10 580 (3.4 %) | portrait (clipped by the eye-shaped `maska` bitmap in the original), edit-box caret, animated sprites on other frames (laser, slider knob, top-left ball), traffic light |

Confirms the palette decoding, the DIB and sprite row order, sprite position/visibility/key colour,
and that Wine's 24-bit palette emulation reproduces the palette RGB exactly. (The M1 note quoted
13 748 from ImageMagick's AE metric, which is not an exact count; corrected.)

## M2 findings

- `LoadGroup` **[code 0x412750]** → `FUN_00408710` (open `<data dir>name`) → `FUN_00406580`: cursors +
  component list at doc+0xa8 ([formats/grp.md](formats/grp.md)).
- `START.PRJ` **[code 0x408520 → 0x4060e0]**: page/group lists are stale editor data; a product key
  (bytes + 0x21 = `Matematyka`) is a third protection check ([formats/prj.md](formats/prj.md)).
- Reference cross-check over all scripts and VideoHolders: every reachable page/group exists;
  `GRDZIEN.GRP` is never loaded.
- TransparentVideoHolder media is the editor's own "Board Video File" (RLE delta frames + 1-second
  PCM audio chunks), not AVI ([formats/bvf.md](formats/bvf.md)); found via the editor's AVI import
  **[code TransparentVideoHolder 0x100020d0]** and `CVideoPacker` (0x100099b0, 0x10009c10, 0x1000a370,
  0x1000a710). The player's decoder is not traced yet; the decoder rules are the inverse of the packer
  and are confirmed by 220/220 frame-0 matches with the separately stored bitmap.
- SpriteHolder images come from `.ydo` animation files (OLE compound file, `Contents` stream)
  **[code SpriteHolder 0x100024b0]**.
- Sound formats: PCM and MS-ADPCM (`WAVEFORMATEX` stored beside the samples) — SDL's WAV loader can
  decode both after wrapping them in a RIFF header (M4).

## Open questions

- Exact meaning of `this+0xe4` (player mode) vs `this+0xe0` (set after loading the first page).
- Video window sizing in `VideoHolder.dll` (W2) — needed for the port anyway.
- `[FONT] size=98`: which objects use it (`FUN_004223a0` on `this+0x9c` and `this+0xa0`).
- TransparentVideoHolder playback: frame timing (+0x7c), +0x70 flag, how audio is synchronised.
- How the engine realises the per-page palettes on an 8-bit display (static colours, `h_11c`,
  `CreateHalftonePalette` import) and which colour of a BitmapHolder item is transparent (+0x04 is
  the candidate) — engine drawing code, M2/M4.
- Meaning of the header fields `h_100`, `h_104`, `h_118`, `h_11c` and of the store tables (M3).
