# The engine (document/view logic)

The original player is an MFC document/view application: the document holds the page, the group,
the project and the script object; the view draws, owns the timers and turns window messages into
script events. The port's `src/engine/engine.c` reproduces that behaviour without a window; the
SDL front end (`src/player/main.c`, `wsm`) feeds it a clock and input and shows its frame.

Evidence labels as in [PORTING_PLAN.md](PORTING_PLAN.md); addresses in `WSMatem.exe` unless noted.
Script-side rules (events, groups, built-ins) are in [script.md](script.md) §5e and §6.

## Start-up

`START.PRJ` is read and its script run once (the globals); then its first page is opened like any
page change. The script object's constructor calls `srand(time(NULL))` **[code 0x40fd45]**, so
`Random()` differs from run to run; the port seeds its MSVCRT-compatible `rand()` with `time(NULL)`
as well (or `--seed` in headless runs). Confirmed on the page pass (M8): with the Unix time of
Wine's start plus 0–2 s as the seed, the port picks the same random videos and tasks as the
original.

## Page rectangle and centring **[code 0x406c2b, 0x40c950; obs]**

The page header's origin and size (doc+0x108..0x114, read as stored) clip the background blit. A
page smaller than the window is centred, as MFC's scroll view does: the three 638×478 pages
`14_3_4_*` appear at (1,1) with black borders under Wine, components and pointer included. The port
draws in page coordinates, centres the frame at render time (borders black, not a palette entry)
and converts mouse positions to page coordinates. A larger page (`14_9_2_3`, 641 wide) is not
moved.

## Timers **[code 0x40c17b, 0x40eb30, 0x40ccc0]**

- The view creates a **housekeeping timer** (id 1, 100 ms) when it is created; it runs for the
  whole session.
- `SetTimer(ms)` (re)starts the **script timer** (id 5; if that fails, id 1); `SetTimer(0)` kills it.
  A page change kills it too.
- Every `WM_TIMER`, whichever timer, first runs the **deferred actions** in this order: a stored
  `MessageBox` text; a pending `CloseGroup` (ends the tick); a pending page change (ends the tick).
  Then, for the script timer, `OnTimer` (re-entry guard; a failing `OnTimer` kills the timer); then
  the animated cursor advances one frame.
- So `LoadPage` takes effect up to 100 ms after the handler (the next housekeeping tick).
- Timer granularity, **decision (2026-12-07)**: the port fires at the exact periods. Windows 95
  rounds a timer up to its 55 ms tick (100 ms → 110 ms, 1000 ms → 1044 ms) and NT to 15.6 ms; the
  only oracle, Wine, fires at the requested period (measured: the housekeeping timer every
  ≈101.3 ms, `tools/wine/cursor_rate.py`), and modelling the 95 rounding would make every script
  timer drift against it. Revisit if an oracle with the real Windows 95 becomes available.

## Page change **[code 0x407c10, 0x4078b0]**

Kill the script timer; if the requested page is the one already open (`_mbsicmp`), stop. Otherwise
notify the old page's components (vtable +0x40), read the page (`<data dir>\name`; failure: "Can't
open page data file" and quit), run the precompiler (with the loaded group's components, which
survive page changes), activate the components (vtable +0x3c), run `OnOpenPage`, mark the page
loaded.

## Closing the program **[code 0x4091e0]**

`CMainDoc::OnCloseDocument` runs however the program closes: the window closed, or the script's
`Exit()` (which posts `WM_CLOSE`). It calls the current page's `OnClosePage` [0x410960], and then,
once (flag 0x43afdc) and in player mode (doc+0xd8), loads the project's close page (doc+0x1f4,
`CLOSE.BDF`) as a page change [0x407c10]: its `OnOpenPage` saves the player's data (`userName`'s
section in `xxx.xxx`, the same five variables as PAGE5's `SaveGlobalData`), then its `OnClosePage`
runs. Progress made since the last save on PAGE5 is kept this way. Port: `engine_quit`, called by
the player when it shuts down (window closed, `Exit()`, or after a script error's message box) and
by `wsm --headless --quit S`; a headless run that only reaches `--until` is cut off like a killed
Wine run, without the close page.

## Fades **[code 0x40eaf0, 0x40e230, 0x40e890]**

`FadeScreen(kind, ms)`:
- kinds 0 (to black) and 1 (from black) animate the palette in a **blocking loop**: the step count is
  calibrated with `GetTickCount` (after 10 steps, ≤ 256, ≥ 2), so intermediate frames depend on the
  machine; the end states are exact. After a fade-out the screen stays black until a fade-in or
  a page change: the new page's palette ends the black, so a page that does not fade in shows at
  once (PAGE5A after a town's vehicle or page16's celebration; Wine: `town_return`, `town_done` —
  the port kept the black until the next fade-in, a black desk, until 2026-12-08). A fade-out while
  already faded out does nothing.
- The palette fade first composes the page (0x40c950) and animates the palette over that picture;
  nothing is repainted inside the loop, and the statements after `FadeScreen` in the handler run
  after it (a fade-in composes once more at its end). On the planet-landing pages (`PAGE8M*`) a
  fade-in is followed by `ShowBitmap(0)` and the landing video: both come after the fade.
- kinds 2–5: random block dissolves [0x40e890], also blocking but without any wait: the page is
  composed, `rand()` picks the blocks (2 calls per block, which moves the `Random()` sequence) and
  they are blitted at once.
- Port: the frame composed at the call is kept and shown, faded by the real time; the engine's
  clock moves to the fade's end at once, so what the handler starts afterwards (a timer, a video,
  a sound: the mixer holds a voice until its start time) starts after the fade, as in the
  original. During the fade no timer and no input is handled — input is queued and replayed
  afterwards, and each timer that fell due fires once (Windows coalesces `WM_TIMER`). Dissolves are
  drawn at once, keeping their `rand()` calls. The fade's real length is the original's `ms`;
  under Wine the calibrated loop ran shorter (a 1000 ms fade-out was 84 % done after 0.5 s), so
  pages that follow a fade open earlier there.
- **[guess]** A fade-in goes to the current page's palette. The original keeps the palette saved
  at the fade-out (view +0x68) and fades back to it; whether opening a page in between replaces it
  is not traced (pages have different palettes: 8 or more distinct ones). Check with the Wine
  oracle on PAGE3 → PAGE4 (fade-out, page change, fade-in).

## Cursor **[code 0x40eba0]**

`SetCursor(i)` with a valid index draws cursor `i` of the loaded group (hot spot from the cursor
record) in software and hides the system cursor; a negative index shows the system cursor again
(−2: not; −3: no `ClipCursor(NULL)`). Closing the group drops the cursors. Frame order of the strip
and row direction follow the sprites **[guess]**. An animated cursor advances one frame on every
`WM_TIMER` (housekeeping and script timer, §Timers): on PAGE3 (housekeeping only) 41 shots of
the resting pointer under Wine, 0.11 s apart, each matched a port frame in order; the rate agrees
to Wine's own timer lag (1.3 %, `tools/wine/scenarios/cursor_rate.scn`, `cursor_rate.py`).

## Printing **[code 0x4121e0, 0x40c5b0, 0x40f5b0]**

`PrintBuffer(width, height)` (only on the diploma page, `WYDRUK.BDF`: `PrintBuffer(595,842)`)
stores the size in the view (+0xc0, +0xc4; −1 when not given) and calls MFC's
`CView::OnFilePrint`: the print dialog, then the view's print routine, which builds an 8-bit DIB of
that size (a value ≤ 0: the page's own), with the page's colours, composes the background and every
component into it at their page positions (no pointer) and sends it to the printer. On the diploma
page that is the whole A4 diploma (595 × 842) although the screen shows 480 rows; the script shows
the diploma's bitmaps and texts just for the print (`DisableScreen`, show, `PrintBuffer`, hide,
`EnableScreen`). Port: the same picture is composed (components clip to the print's height for the
time) and saved as a PNG in the user data folder (`wydruk-YYYYMMDD-HHMMSS.png`) with a message box
naming the file — the stand-in for the print dialog (port addition); headless runs write
`OUT/print-<ms>.png`. Under Wine the original opens the real print dialog (`print_diploma` closes it
with Escape).

## Movies (VideoHolder) **[VideoHolder.dll: 0x10003c70, 0x10003b90, 0x10003470]**

`Video_Holder.Play(i)` creates an MCI window (`MCIWndCreate`, popup, no menu/playbar, all
notifications) at the page origin, sized by the movie (the 0x6c-byte record holds only a title at
+0x20 on the disc), opens the AVI (`MCIWNDM_OPEN`), seeks to the start and plays (or plays a range
when the component's from/to fields are set). The window is subclassed: a **left or right button
press** in it fires `MouseClickOn(i)`; the end of playback fires `TheEnd(i)` (the window's mode
notification, `MCIWNDM_NOTIFYMODE` → stopped, handler 0x10001120). `Stop()` [0x10003b00] hides the
window and sends `MCI_STOP`, so the mode turns to stopped and `TheEnd` fires as well (not for a
movie already at its end): PAGE8, PAGE9 and PAGE11 skip their movie on a click with `Stop()` alone
and go on from `TheEnd`. The port fires it during `Stop` [guess: Wine delivers no clicks to the MCI
window, W2, so the moment is not checked]. The window lies above
the view, so the view gets no mouse input where it covers the page, and it is not part of the
palette fade.

Movies: Indeo 3 (IV32) 640×480 at 10 fps with PCM 22 050 Hz mono 16-bit (`V1`–`V9.AVI`). The port
parses the AVI itself (`src/media/avi.c`) and decodes Indeo 3 with libavcodec (`src/media/indeo.c`,
D3); the picture is drawn over the frame in RGB, the sound goes to the front end's audio stream,
kept 0.5 s ahead of the picture. Pixel identity is not possible here (Intel's codec dithers to the
palette on an 8-bit screen, R2): movie areas are masked in comparisons.

## Input

Mouse and keys as in script.md §5e. The front end maps SDL keys to Windows virtual-key codes and
SDL's double clicks to `WM_LBUTTONDBLCLK`. Keys reach components after the script (vtable +0x64,
from the highest depth down, page components first; the taker gets the key up +0x68). `WM_CHAR`
[0x40eec0] (`engine_char`) runs `OnKeyDown(char)` and the same component pass, then forgets the
remembered key, so a typed letter's release fires no second `OnKeyDown`. The front end sends SDL
text input as CP1250 characters and adds the characters Windows makes for Backspace, Tab, Enter and
Esc. Alt+Enter and F11 switch between the window and full screen (port addition; `--fullscreen`
starts there): the 640×480 frame is scaled, letterboxed, and neither key nor its release reaches the
page (only the Alt press itself does). How it is scaled is `--scale` or F10 (cycles; the key stays
away from the page too), remembered in `scale.txt` in the user data folder: `pixelart` (default,
`SDL_SCALEMODE_PIXELART`), `nearest`, `linear`, `integer` (nearest at the largest whole factor,
wider border). Nearest by a factor that is not whole (1080/480 = 2.25) draws source pixels 2 or 3
screen pixels wide, so the fonts' 1-pixel strokes look uneven; pixel-art sampling keeps every pixel
the same width and blends only the edges between them. Without a DISC argument the player takes the first `.iso`
next to the program, else the image chosen last time (`disc.txt` in the user data folder), else
asks in an open-file dialog and remembers the choice; start-up failures (no image, an unreadable
one) show a message box. The window has the port's own icon (port additions, for the release
packages). Headless: `--goto PAGE` starts at a page after `START.PRJ` (port addition), `--drag S
"X,Y X,Y…"` (press, moves 20 ms apart, release), `--type S TEXT` (key down, character, key up per letter, 150 ms apart; `\n` Enter,
`\b` Backspace), `--key S VK` and `--move S X Y` (the pointer moves, no button). `--mouse X Y`
moves the pointer there when the page opens; `--rest X Y` only puts it there (the original learns of
the pointer from `WM_MOUSEMOVE` alone, so nothing hovers until it moves, as on the Wine pass where
the pointer is parked before the page is up). `--only S0 S1` (repeatable) saves shots only inside
those windows, so long scripted runs (`tools/wine/scenario.py`) do not write every frame.

## Status (M4, 2026-11-30)

- Runs the intro on the disc image: `PAGE1` movie → `TheEnd` → `PAGE2` movie → `PAGE3`, with sound,
  fades and timers; a click on a movie skips to `PAGE3`. Headless timeline equals the Wine run's
  (PAGE3 visible at 90 s in both); `tools/check.sh` step 7.
- `PAGE3` against the Wine screenshot at 100 s: M4 10 799 pixels differed (3.5 %); with the
  component framework, SpriteHolder and BitmapHolder (M5, [components.md](components.md)) and the
  pointer where Wine's rests (screen centre, `--mouse 400 300`) the frame is **identical**; at other
  times only the cursor's animation phase and the edit box caret (M6) differ (`check.sh` step 8).
- Open: the fade-in palette after a page change, `EnableScreen`/`DisableScreen`/`ShowBuffer` (the
  port freezes the picture while disabled **[guess]**); no comparison has failed on either. Timer
  granularity is decided (§Timers); `MessageBox` (0x417350) is never called on the disc.
