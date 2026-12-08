# Components at run time

Pages and groups hold components (one DLL per class). The player talks to each component through
two interfaces: the **host interface** (drawing, input, timing; called by `WSMatem.exe`) and the
**dual `IDispatch` interface** (the script methods, `Component.Method(…)`). Components report back
through an event sink (script events, [script.md](script.md) §5e) and a host callback object
(invalidate, hit test). Storage formats: [formats/bdf.md](formats/bdf.md).

Evidence labels as in [PORTING_PLAN.md](PORTING_PLAN.md). Addresses: `WSMatem.exe` for the view,
the class's DLL otherwise.

## Host interface **[code WSMatem 0x40c950, 0x40550d, 0x40d8b0, 0x40da50, 0x40db40]**

Vtable offsets as called by the view (component object + 0x10c):

| Offset | Use |
|---|---|
| +0x20 | depth range (lowest, highest level of the component's items; −1, −1 if none) → doc+0x100/+0x104 |
| +0x24 | draw(clip, level, bits): draw the items of one depth level into the 8-bit frame |
| +0x3c | activate(1) after a page/group load (resets the items to their stored initial state) |
| +0x40 | deactivate (page/group change) |
| +0x44 | Serialize |
| +0x48 | button down(point, level, &handled) |
| +0x4c | button up(point) — to the component that took the button down |
| +0x50 | double click |
| +0x54 | mouse move(point, level, &handled) — hover |
| +0x58 | mouse leave(flag) — the hover moved to another component |
| +0x60 | right button up |
| +0x64 / +0x68 | key down / key up |
| +0x74 | tick(now): called from the main loop after every round of messages (`GetTickCount`) |

The view's rules:
- **Drawing** [0x40c950]: background (the page DIB, or a fill with colour doc+0x11c), then for each
  level from doc+0x100 to doc+0x104 the **group's components first, then the page's**; then the
  software cursor. Rows are bottom-up; a transparent colour < 0x100 is skipped, ≥ 0x100 means
  opaque [blit 0x42dc00]. Nothing is drawn while the screen is disabled (view +0x70).
- **Hover and clicks** [0x40dd29, 0x40d8b0]: from the highest level down, **page components before
  the group's**; the first component that sets `handled` takes the hover (or the click).
- **Ticks** [0x40550d]: page components, then the group's, every pass of the message loop — the
  animation clock is effectively continuous.
- Components ask for redraws through the host callback (+0x0c invalidate(rect, level); level −1
  = from the background up). The port recomposes the whole frame every time it presents, which
  gives the same picture.

## SpriteHolder **[SpriteHolder.dll]**

**State.** The stored 0x8c-byte sprite record *is* the run-time object [Serialize 0x10006ea0]; on
load `+0x00` (image index) becomes a pointer and `+0x18` (current depth) = `+0x04`.

| Record | Field |
|---|---|
| +0x04 | initial depth; +0x18 current depth |
| +0x08, +0x0c | initial position (ints; also written back in the editor) |
| +0x10 | initially visible; +0x88 visible |
| +0x14 | stopped (`StopAnimation`) |
| +0x1c | click mode (from image +0x10 at activation) |
| +0x30, +0x40 | old / new rectangle (redraw after a move); +0x50 moved flag |
| +0x54 | frame; +0x5c phase |
| +0x58 | movement angle (degrees) |
| +0x60, +0x64 | unit step (float) |
| +0x68, +0x6c | position (float; drawn at the truncated value, `_ftol`) |
| +0x70, +0x74 | target of `GotoXY`; +0x78 step, +0x7c step count |
| +0x80 | time of the next frame (`GetTickCount`) |
| +0x84 | finished (no further frames or steps until restarted) |

Image block header: +0x00 phase count, +0x10 click mode, +0x14 collision mode, +0x18 directional
phases, +0x1c phase for click mode 3, +0x20 hover events, +0x24 pixel-exact hit test, +0x28
initial phase, +0x2c clickable, +0x30 dragged sprite on top. Phase record (0x4c bytes at +0x6c):
+0x00 frames, +0x04 transparent colour, +0x08 transparent flag (opaque if 0), +0x0c direction
angle, +0x10 strip width, +0x14 frame width, +0x18 height, +0x1c speed (pixels per step), +0x20
frame time (ms), +0x24 end mode, +0x48 strip offset.

**Activate** [0x10006d90]: depth, initial phase (image +0x28), visibility and position from the
record; frame and angle 0; next frame = now; not moving, not stopped; *finished* unless the phase
has speed 0 and more than one frame (so moving and single-frame phases do not animate until
asked); click mode from the image; dragging allowed.

**Draw** [0x10006860]: the visible sprites of the level in record order, current phase and frame,
transparent colour only if the phase's flag is set; a dragged sprite last if the image asks.

**Tick** [0x10007c00] (if active and timers enabled), per visible, due (now > next), not stopped,
not finished sprite: next += frame time; with ≥ 2 frames the frame advances, and past the last
frame the end mode applies — 0 loop, 1 stay on the last frame + finished + **`EndAnimation(id)`**,
2 rewind + finished + **hidden**; then a `GotoXY` move takes one step of `speed × unit step`, the
last step snaps to the target, finishes and fires **`InPlace(id, x, y)`**.

**GotoXY(id, x, y)** [0x100086e0]: speed 0 → no move. Otherwise the angle is `asin` of the
vertical offset over the distance in degrees, mapped by quadrant (`(90 or 270) − A) mod 360`);
directional images pick the phase whose angle (+0x0c) is nearest; unit step = (sin(180° − angle),
sin(270° − angle)), components below 0.001 set to 0; step count = larger axis distance / (speed ×
that component), at least 1; finished = 0, next frame = now.

**Position setter** [0x10008360] (`MoveTo`, steps, dragging) with the image's collision mode: 1 —
overlapping another visible sprite of the same level stops the sprite (finished) and fires
**`Crash(id, x, y, angle)`** without moving; 2 — the host's hit test (+0x10) decides **[not traced,
the port: no hit]**.

**Mouse** — hit test: inside the rectangle *including* its right/bottom edges, and on a
non-transparent pixel when the phase is transparent and the image asks (+0x24). The pixel is
read at strip + (top + height − 1 − y) × row length + frame × width + (x − left) [0x100072aa], so
on the bottom edge (y = top + height) it is the byte one row *before* the strip (the phase table
or the previous strip), normally not the transparent colour: the sprite takes the row of points
just below its picture. Seen under Wine on 14_4_4_2 (M9.2), where a seed lying just above
another takes the press meant for it; the port reads the same byte.
- move [0x100076c0]: topmost hovered sprite of the level (visible, clickable, hover enabled) →
  **`MouseMoveIn(id)`** when it changes; leave [0x10007bd0] → **`MouseMoveOut(id)`**; a dragged
  sprite follows the mouse (setter, with collisions).
- button down [0x100071e0]: topmost clickable visible sprite → **`MouseClickOnDown(id)`**, then
  the click mode: 1 start dragging (if allowed), 2 hide, 3 switch to the image's click phase.
- button up [0x10007540]: **`MouseClickOnUp(id)`**; ending a drag in mode 1 fires
  **`MouseDrop(id, l, t, r, b)`**.

**Methods** (dual interface, dispatch ids 0x60020000+): `GotoXY`; `ChangePhase(id, p)` [0x10008c00]
(frame 0, phase p, a running move is re-aimed, next = now, finished = 0); `MoveTo(id, x, y)`
(immediate, setter); `ShowSprite` [0x10008190] (visible, frame 0, next = now — *finished stays*);
`HideSprite` [0x10008290]; `StopAnimation` / `ContinueAnimation` (keep the remaining time);
`SetDeep(id, d)`; `GetPosition(id, &x, &y, &deep)`; `DisableDragMode(id)` (click mode 0);
`DisableTimers` / `EnableTimers`; `SynchronizeTimers` (next = now for running sprites);
`CompEnableDrag` / `CompDisableDrag`.

Open: the host hit test of collision mode 2; click mode 3's step recomputation in detail; the
directional flag (+0x18) is 1 on every image of `PAGE3` — check with the oracle that moving a
sprite does not switch its phase when all phase angles are 0.

## BitmapHolder **[BitmapHolder.dll]**

Item header (0x80 bytes, then 8-bit bottom-up rows): +0x00 transparent flag, +0x04 transparent
colour, +0x08 rectangle (l, t, r, b), +0x18 depth, +0x1c initially visible, +0x20 visible, +0x34
name, +0x40/+0x44 initial position.
- Activate [0x10002230]: visible = initial; rectangle moved to the initial position (size kept).
- Draw [0x10002010]: visible items of the level, transparent colour only if flagged.
- `ShowBitmap(i)` / `HideBitmap(i)` [0x10002bb0, 0x10002c20]; `MoveTo(i, x, y)` [0x100026c0]
  (keeps the size).
- `GetPixel(id, x, y, &ref)` [0x10002ca0]: the item's palette index at (x, y) from its top left
  (rows bottom-up, row length and height from its current rectangle, as the hit test); 0 for a
  bad id or a point outside. The dial pages 14_4_3_2 and 14_4_4_2 read their number maps with it
  (an invisible item: visibility is not checked).
- `EnableDrag` / `DisableDrag` [0x10002d30 / 0x10002d50] set a flag (interface +0x1f0) to 1 / 0; dragging is not
  done (unused on the disc).
- Mouse (vtable at 0x10009210): item flags +0x24 draggable, **+0x28 takes clicks**, **+0x2c hover
  events**, **+0x30 pixel test** (with the transparent flag: the transparent colour is not hit; rows
  bottom-up, the row length from the rectangle). Hover [0x100027e0]: the last visible item of the
  level with +0x28 and +0x2c that is hit; a new one releases the host's hover (+0x38) and gets
  **`MouseMoveIn(index)`**; leave [0x10002940] → **`MouseMoveOut(index)`**. Button down
  [0x100024e0]: the last visible item of the level with +0x28 that is hit gets
  **`MouseClickOnDown(index)`** — `bitmapID` is the item's index. In player mode the DLL writes its
  "handled" 1 into the point's x instead of the flag: the host (0x40d8b0, one POINT for every
  component) goes on routing the click, **at x = 1**, to the components after it, and since no
  component took it, no button up comes back: **`MouseClickOnUp` is never fired** [0x10002650 is
  only reached through the host's pressed component, 0x40da50]. Used by 13 pages (the museum's
  exhibits on PAGE13, PAGE5, tasks 14_1_*, 14_5_5/6, 14_A_4); before, the port had no BitmapHolder
  input at all (the museum scenario found it).

On `PAGE3` the item `maska` (depth 1, transparent colour 180) lies over the portrait sprite
(depth 0): this is the eye-shaped clipping of the face.

## HotSpotHolder **[HotSpotHolder.dll]**

Record (0x64 bytes + a string): +0x00 rectangle (l, t, r, b), +0x14 hover events, **+0x18 id**
(scripts and events address hotspots by id, not by index), +0x1c depth, +0x20 enabled. After the
records: the editor's next id and a component flag (+0x1c8) that draws the hotspots as frames
with their id and string and lets sprites hit them; it is 0 on the whole disc, so hotspots are
invisible and never hit by sprites.
- Activate [0x100031d0]: **every hotspot enabled** (scripts disable some in `OnOpenPage`).
- Hover [0x10003b80]: `PtInRect` (right/bottom edge excluded), hover flag, enabled →
  **`MouseMoveIn(id)`**; leave [0x10003e30] → **`MouseMoveOut(id)`**.
- Button down [0x100035c0]: edges included, enabled → **`LeftButtonClickOn(id)`**; button up
  [0x10003720] → **`LeftButtonClickOnUp(id)`**; double click [0x10003e70] → `DBLClickOn(id)`.
  `RightButtonClickOn` and `DBLClickOn` are not used by any script.
- `EnableHotSpot(id)`, `DisableHotSpot(id)`, `MoveTo(id, x, y)` (keeps the size),
  `PointInHotSpot(id, x, y, &r)` (`PtInRect`; only ever sets r to 1; ignores "enabled").

**Hover between items** [WSMatem host callback +0x38, 0x40d3e0]: a component taking the hover
first asks the host to release it, which calls the previously hovered component's leave
(+0x58) — so moving from one item to another, even inside one component, gives Out then In.
**Hit test** [host +0x10, 0x40cfb0]: asks the group's components, then the page's, through
+0x6c (rectangle, depth; depth < 0 = any): sprites (visible, not the moving one) and hotspots (if
the flag above is set) — SpriteHolder collision mode 2.

## Sounds: AudioHolder and Sound **[AudioHolder.dll]**

AudioHolder sounds are RIFF WAVE streams (PCM, 22 050 Hz, 16-bit, mono or stereo) with a
0x5c-byte record (+0x00 **loop**, +0x04/+0x08 offsets of the stream in the file); Sound stores
raw samples (PCM or MS-ADPCM) with a `WAVEFORMATEX`.
- One DirectSound buffer per sound: **a sound is a single voice**. `PlayDSound(i)`
  [0x10002790]: playing → back to the start; a buffer that stopped but has not been released yet
  → nothing; otherwise a new buffer plays (looping if +0x00). Sounds longer than 6 s are streamed
  through a half-buffer (transparent to scripts).
- A 100 ms window timer runs while any sound plays; on each tick a stopped buffer is released
  [0x10002cb0], which fires **`EndPlaySound(i)`** (events are enabled by Activate). Looping sounds
  never end by themselves. `Stop(i)` is the same release (so it fires `EndPlaySound` too);
  `StopAll` releases all.
- `PlayDSoundEx(i, volume, pan, freq)` [0x10003190]: play, then `SetFrequency`, `SetPan`,
  `SetVolume`; `SetPlayDSoundParameters` [0x10003240] the same on a playing sound only. Values out
  of range (volume −10000…0 hundredths of dB, pan −10000…10000, frequency 100…100000 Hz) become 0.
- Checked against Wine's DirectSound trace (`tools/wine/sound_events.py`, 4 scenarios): every
  start of a sample, of a streamed sample and of a TransparentVideo soundtrack, in order and size
  (154 of 155; the other is a race between a sound's end and the 100 ms release tick, whose phase
  drifts with Wine's 1.3 % slow timers). Wine sizes MS-ADPCM buffers by its own ACM
  (`acmStreamSize`): 15 samples more than the blocks hold (133 614 against 133 584 bytes on
  PAGE13); the port keeps the format's count.
- `ReleaseDirectSound()` / `CreateDirectSound()` close and reopen the device (PAGE1 releases it
  for the movie); sounds do not play while it is closed **[guess for what happens to playing
  buffers]**.
- The **Sound** class has the same methods plus `PlayExtern`/`PlayExternEx` and a
  `StartPlaySound` event, none of which any script uses; the port gives it AudioHolder's rules.
  Its **loop flag is record +0x04** [Sound.dll 0x10002ec0: `IDirectSoundBuffer::Play` with
  `DSBPLAY_LOOPING` if +0x04; 0 on 1 137 sounds, 1 on 201]; its +0x00 is a stale pointer, non-zero
  on all 1 338 — until 2026-12-01 the port read it as the flag, so every Sound.dll sound looped and
  no `EndPlaySound` came (pages waiting for a speech, e.g. 14_1_1_4, never started).

Port: a software mixer on the engine clock (DirectSound volume/pan/frequency), rendered 60 ms
ahead and handed to the front end; the movie soundtrack is a voice too. After the program stood
still (the print message box, a dragged window, any hitch) the mixer catches up on the time missed
at once; queued for the device, that would delay all later sounds by as much for good, since what
goes in and what the device plays match afterwards. The original's DirectSound buffers play on
meanwhile, so the front end drops it (src/player/main.c `on_audio`): more than 250 ms waiting is
cleared down to the engine's 60 ms lead; a whole second whose least waiting stays above 100 ms
(lasting lag after a shorter hitch; steady play stays below) has the extra over 50 ms left out of
the sound coming in. Before 2026-12-08 every stall delayed all later sounds by its length.

## TransparentVideoHolder **[TransparentVideoHolder.dll]**

Per video (record +0x4e8…+0x564 at run time): depth +0x554 (initially +0x510), position
+0x54c/+0x550 (initially +0x508/+0x50c), "show last frame" +0x4e8 and "show first frame"
+0x4ec (initially +0x500/+0x504), finished +0x4f0.
- Draw [0x100067a0]: the playing video's picture; otherwise, if not finished and "show first",
  the stored first frame; if finished and "show last", the last picture. Transparent colour
  +0x74 only if +0x70.
- `Play(i, volume)` [0x10007490]: stops the current video (no event), resets the two "show"
  flags from their initial values and plays (frames every rec+0x7c ms, the soundtrack through
  DirectSound). The end of the video fires **`TheEnd(i)`**. The second argument is the
  soundtrack's **volume**, handed to `IDirectSoundBuffer::SetVolume` [0x10009730, vtable +0x3c]
  in hundredths of dB; scripts pass 0 or −10000 (silent). The 442 `Play(i, -10000)` calls are the
  robot's talking loop (GRCURS, GRELEM, GRP video 35, GRPAN, GRWM) and the videos of page16 and
  PAGE5C: their 25 soundtracks are filled with 0x80 bytes, as 16-bit samples a constant −32640,
  which played aloud pushes every other sound into clipping (until 2026-12-08 the port did).
- `Stop()` [0x10007600]: stops and fires **`TheEnd(i)`**. `ResetVideo(i)`: Stop, then first frame
  shown, not finished. `ShowFirsLastVideoFrame(i)` / `HideFirsLastVideoFrame(i)` set / clear both
  flags. `MoveTo`, `SetDeep`, `GetPosition`, `GetDeep`.
- Mouse (host table 0x100100a8; player mode, +0x48 ≠ 0), from the last video down at the level:
  stored flags rec+0x4f4 hover events, **+0x4f8 mouse events**, +0x4fc pixel-exact test (with
  the transparent colour on, +0x70: a point on colour +0x74 of the picture shown misses: the
  playing frame, the last picture once finished, else the first frame; no picture hits).
  - Button down [0x10007640]: a video at the level that is drawn (playing, or first frame shown,
    or finished with its last shown), hit in its rectangle (+0x54c/+0x550, +0x80 × +0x84) and by
    the pixel test, with +0x4f8: takes the click (+0x374) and fires **`MouseClickOnDown(i)`**;
    button up [0x10007860] fires **`MouseClickOnUp(i)`**.
  - Move [0x100078c0]: a video with +0x4f8 at the level whose first frame is shown or that
    finished with its last shown, with +0x4f4, hit (rectangle; the pixel test unless it plays):
    a new one releases the host's hover (+0x38) and gets **`MouseMoveIn(i)`** (+0x378); leave
    [0x10007c30] fires **`MouseMoveOut(i)`**.
  - In editor mode the button down starts dragging the video instead (not ported).
- Open: the player object's exact timing (audio-driven or timer-driven, 0x10008cd0/0x10009730).

## CVarStorage **[WSMatem.exe 0x42bf90…0x42c9f0]**

The user data file (`storage.OpenStorage("xxx.xxx")` on PAGE3), read whole into memory and
written back whole by `CloseStorage` (or a new `OpenStorage` on the same variable) only: no
destructor writes it [the only callers of 0x42c0d0], so a store left open loses its changes
(PAGE3 opens one and appends an empty login section; unless the page closes, nothing is written —
the `cursor_rate` scenario showed the port writing it). Sections are `[SectionOpen]<name>` … records … `[SectionClose]`; a record
is `u32` name length, name, `u32` size of the rest, `u32` type (script type number), `u32` count
(0 = scalar), data (4 bytes per number, `u32` length + bytes per string, 4 × `u32` per rectangle).
- `OpenSection(name)` compares only `strlen(name)` bytes after the marker (a **prefix match**:
  "Al" finds "Ala", leaving the cursor inside the name); a missing section is appended empty.
- `SaveVar(v)` replaces the record with the same name, type and count from the cursor up to the
  next marker, or inserts a new one at the cursor. A replacement of another size has an
  off-by-8 in the original [0x42c5f0]: the length grows by (new − name − rest + 4) instead of
  (… − 4), so 8 bytes of uninitialised heap land at the end of the file each time (zeros under
  Wine; the port appends zeros, byte-identical to Wine's file in `save_relogin`); `LoadVar(v)` reads it, or **clears the
  variable** if there is none. `CloseSection` puts the cursor at the start of the file;
  `DeleteSection(name)` removes a section; `EmptyStorage` empties the file.
- Writers on the disc: PAGE3's `OnClosePage` (the login section: `userLog`, `faceTab`; it loads the
  chosen player's section), PAGE5's `SaveGlobalData` (on the way out through the room's exit) and
  `CLOSE.BDF`'s `OnOpenPage`, run whenever the program closes (engine.md §Closing).
- Port: files in the user's data directory (`SDL_GetPrefPath`), in memory for headless runs
  unless `--save DIR`; same format as the original's, byte for byte against Wine
  (`tools/wine/scenarios/save_*.scn`). `tools/storage.py dump|set` lists a file and changes
  numbers in place (prepared players for scenarios: `almost_done.xxx`). A record's size counts its
  own 4 bytes; the 8 bytes of SaveVar's off-by-8 sit at the end as zeros.

## FontControl **[FontControl.dll]**

TextHolder and EditBox each own one (serialised after their data, [formats/bdf.md](formats/bdf.md)).
Interface as EditBox calls it: +0x24 get slot 0x100027b0, +0x38 set surface 0x10002bc0, +0x4c
select 0x10003a00, +0x50 draw character 0x10003af0.

- **Slots**: 50; record +0x000 glyph pointers, +0x400 advance, +0x800 cell width, +0xc00 cell
  height, +0xc04 background (transparent) index, +0xc08 blank glyphs, +0xc0c outline, +0xc10
  outline colour, +0xc14 ink colour, +0xc18 outline width, +0xc1c extra spacing, +0xc20 outline at
  every offset, +0xc28 glyphs follow, **+0xc48 `LOGFONTA`**.
- **Select**(slot, bits, mode, colour a, colour b, rectangle, &height): glyph positions are relative
  to the rectangle's top left and clipped to it (∩ surface); bits NULL = measure only. An outline
  font forces mode 4 with colour a = its ink colour.
- **Draw character**(c, x, y, &w): w = cell width + spacing. A glyph the page does not store is
  **rendered on demand** [0x10001c00]: `CreateFontIndirectA` of the slot's LOGFONT, cell =
  `GetTextExtentPoint32A` (+ 2 × outline width), `DrawTextA(DT_SINGLELINE)` white on black (outline
  fonts: at the 4 or 8 offsets around the centre, or at every offset), `GetDIBits` to 8 bits; the
  space's corner pixel is the background index, other pixels become the ink colour, or for outline
  fonts the ring the outline colour and the centred copy the ink colour; the cell width and height
  are updated. So typed text depends on GDI — see raster below.
- **Blit modes** [0x10008600], source pixel s, key = background index: 0 opaque (s = key → colour b,
  else colour a), 1 ink only (colour a), 2 background only (colour b), 3 transparent copy, 4
  transparent copy that leaves pixels already in colour a alone — **except the last (width & 3)
  pixels of each row**, which the loop copies unconditionally.
- Port (`engine/font.c`, `engine/raster.c`, decision D6): FreeType draws the missing glyphs —
  monochrome, hinted with the v35 TrueType interpreter (device advances from `hdmx`), ascent and
  descent from `VDMX` when present, simulated bold drawn twice one pixel apart. Font files: the
  player's own Windows fonts (times/arial/ariblk/arialn…) wherever found, then Liberation
  Serif/Sans/Sans Narrow; Arial Black has no free equivalent (Liberation Sans Bold stands in).
  `wsm-tool fontcheck` re-renders the 2 217 glyphs the pages store (GDI output of the real fonts)
  and compares (only the pixels inside the glyph width: the stored rows' padding holds leftovers).
  With Liberation every Arial and Times New Roman width agrees (806 of 806), bitmaps do not. With
  the real Windows fonts (core-fonts package): **2 171 widths agree (97.9 %; the rest are Arial
  Narrow, not in that package) and 1 059 bitmaps are identical (47.8 %)**; the other bitmaps differ
  by single pixels (FreeType's monochrome rasteriser is not Microsoft's; the v35 and v40
  interpreters give the same result). Simulated bold (Arial Black at weight 700): drawn twice one
  pixel apart, text extent + 2 (all stored widths agree). A runtime glyph whose cell height differs
  from the slot's is cut/padded to it (the original would read stored glyphs with the new height).
  Font file names are matched case-insensitively (`Arial.TTF`, `ARIAL.TTF`, `arial.ttf`).

## EditBox **[EditBox.dll]**

Host table 0x1000f778 (+0x20 depth range 0x10002750, +0x24 draw 0x10002c00, +0x3c activate
0x10003d70, +0x44 Serialize 0x10003ee0, +0x48 button down 0x10005250, +0x4c button up 0x100058b0,
+0x54 mouse move 0x10006dd0, +0x58 leave 0x100071f0, +0x64 key down 0x100062a0); methods
0x1000f740: `Create` 0x10007470, `SetText` 0x10007740, `SetMask` 0x10007860, `GetText` 0x10007940,
`MoveTo` 0x10007a90, `Destroy` 0x10007b40, `SetFocus` 0x10007c50 (core 0x10004580). Events:
`TextEqalMask(id)`, `ClickOnText(id, segment)`, `Enter(id)`, `MouseMoveIn(id)`, `MouseMoveOut(id)`.

**Boxes** (0x288 bytes, up to 50): +0x00 field length of a script box, +0x08 rectangle, +0x18
depth, +0x1c font slot, +0x20 ten **styles** of 0x34 bytes (+0x00 blit mode, +0x04/+0x05 colours,
+0x0c type: 0 static, 1 movable, 2 editable, +0x10 case: 1 lower, 2 upper, +0x14 letters can be
dragged, +0x18 fixed cells, +0x1c frame colour, +0x20 cell width), +0x22c shown, +0x230 initial
text, +0x234 text, +0x238 mask, +0x23c/+0x240 scroll, +0x244 mask compare ignores case.

**Text markup**: `[d` starts a segment in style d, `]` returns to style 0, `[[`/`]]` are the
brackets (the escape also swallows the next character). After an editable style's digit,
`/l<n>` (field length, the field then occupies n cells: n spaces are drawn under it and the pen
continues after them) and `/o` (overwrite), then a space. `Create(x, y, w, h, depth, &id,
editable, maxlen)` makes `[0/l<maxlen> ]` with style 0 = the component's default style (data block
+0x114), type 2 if editable; ids are consecutive from the number of boxes. `SetText(id, s)` stores
`[0/l<maxlen> s]` (or s), `GetText(id, buffer, n)` strips `[0/l<maxlen> ` and the last character
for script boxes and writes **into the script's CString buffer** (the interpreter passes a CString
variable given to a pointer parameter by reference). `SetText`/`SetMask` and inserting or deleting
compare text and mask (`strcmp`, `_stricmp`) → `TextEqalMask`.

**Focus** (`SetFocus(id, field)`, Tab, clicks): the box's markup is walked with the font metrics;
the requested editable field [0x10004430] becomes the edit buffer (+0x1f4, its place +0x200/+0x204,
the rest +0x220), the **caret goes to the field's start**, 2 pixels wide, one pixel shorter than
the line at both ends, scrolled into view (right edge − 10). `SetFocus(-1)` ends editing. The caret
blinks every **200 ms** (window "EBTimer Wnd", `SetTimer(200)`) and is drawn after the boxes on
every level's pass in the caret colour (data byte +0x3c). The port clips it to its box as well
**[obs]**: on `14_9_3_2` (a 50-pixel box, a 52-pixel line) Wine shows the caret down to the box's
bottom only, although the DLL fills the whole rectangle [0x10003110]; the host's redraw of the
invalidated caret rectangle (blink, +0x0c) is the likely clip.

**Keys** [0x100062a0], only for the focused box's depth level: Backspace, Delete, Left, Right,
Home, End, Tab (next editable field), Enter (`Enter(id)` — not marked handled), printable
characters by MSVCRT `isprint` in the "C" locale, i.e. **0x20–0x7e only** (Polish letters cannot be
typed). The handler gets both virtual-key codes (key repeat/release pass) and WM_CHAR characters,
so `#$%&'(.` arrive as End, Home, Left, Up, Right, Down, Delete. Case conversion by style +0x10.
Insert mode; at the field length (`/l`) a character overwrites the one under the caret.

**Mouse**: hover fires `MouseMoveIn` on entering a box (after releasing the previous hover) and
`MouseMoveOut` from the leave call. A press [0x10005250] (boxes from the last) finds the segment
under the point [0x10004b80]; on a segment: `ClickOnText(id, segment count)`, then the caret goes
to the field's start, or under the pointer when the same field is clicked again; elsewhere in the
box: `ClickOnText` and `SetFocus(id, 0)` unless the box already has the focus.

**Letter dragging** (style +0x14; the five `14_7_*` subtraction tasks): in the same-field press
the caret walk starts from the current index and, if no letter was passed, steps back by the
line height (the select call's output), as the original. If the pointer is then on the letter
(caret + width ≥ x) and the field has letters left, the letter is picked up [0x1000565b]: +0x234
set, the letter +0x238, its rectangle +0x23c (the caret's, one pixel taller at both ends, the
letter's width), the field rectangle +0x24c, its place +0x25c (skipped when the box is drawn).
It follows the pointer (mouse move) and is drawn after the caret in the field's style at its
rectangle [0x10002830]. Released inside the box and the field [0x10005bd7], the letters are
counted from the field's left in steps of the **dragged letter's** width; the letter changes
places with the one under the pointer (not itself), the box text is rebuilt and compared with
the mask (`TextEqalMask`). **Unreachable on the disc:** on all five pages a page hotspot on a
higher level covers the letters and takes every press (Wine: a press and drag on a typed digit
leaves it in place, as in the port).

**Not ported yet** (logged when the data asks for them): movable segments (type 1: drag between
boxes, draw 0x10002830), the on-screen keyboard (data +0x158/+0x168: keys as glyphs at
positions, drawn by the box draw), stored boxes' Serialize details, the editor mode.

PAGE3 (player name): seven boxes `Create(190, 216 + 36 i, 185, 34, 3, &id, 1, 20)`, Times New
Roman −19 outline font. Typing, Enter → PAGE4 → PAGE5 runs as in the original (the user data
file is byte-identical to Wine's; `check.sh` step 10).

## TextHolder **[TextHolder.dll]**

Host table 0x10011eb8 (+0x20 depth range 0x10006660, +0x24 draw 0x10006720, +0x3c activate
0x10006ef0, +0x44 Serialize 0x100075a0, +0x48 button down 0x10007c90, +0x4c button up 0x100086c0,
+0x54 mouse move 0x100086d0, +0x58 leave 0x10008a90, +0x6c hit rectangle 0x10006580); methods
0x10011e64 (21: ShowText 0x10008ca0, HideText 0x10008cf0, SetText 0x10008d40, SetTextColor
0x10008e40, StartScroll … DisableMouse). Events: `ClickOnText`, `EndOfSynchroText`, `PlayMark`,
`ScrollTextUp/Down`, `EndScrollText`, `MouseMoveIn`, `MouseMoveOut`. Scripts use only `SetText`
(39 pages), `SetTextColor`, `ShowText`, `HideText` and the click/hover events.

**Item** (0xc4 bytes, 192 on the disc): +0x00 x, y, w, h, +0x10 depth, +0x14 font slot, +0x18
selected `/` segment, +0x1c second font slot, +0x20 its blit mode, +0x24/+0x25 its colours, +0x28
rectangle, +0x38/+0x39 colours a/b, +0x48 initially visible, +0x4c visible, +0x50 lines centred,
+0x54 background filled, +0x58 blit mode (1 on the whole disc: ink in colour a), +0x60/+0x64 text
offsets y/x, +0x68 text height less one line (a single or empty line: its height), +0x6c text
width, +0x70 sound of a synchronised reading, +0x74 scroll zones, +0x78 zone speed, +0x7c current
scroll speed, +0x5c scroll timer, +0x8c takes the mouse. Texts on the disc are plain (labels, digits).

- **Activate**: visibility from +0x48, mouse on. `SetText` stores the text and measures it
  (FontControl +0x3c: advance + spacing per character, lines by `\n`, an empty line +0xc24 high);
  `SetTextColor(id, c)` sets colour a; `ShowText`/`HideText` the visibility.
- **Draw** = FontControl's text drawing +0x40 [0x10002d00] in the item's rectangle (∩ clip):
  pen at rectangle + offsets; glyphs at their cell width and height, advance + spacing (outline
  fonts overlap by twice the outline; blit mode 4 keeps the neighbours' ink); centred mode measures
  each line first (x = left + (width − line) / 2, truncated); a line break moves down by the cell
  height (an empty line by +0xc24); markup `[`…`]` (second font), `/` (segments, the selected one in
  the second font), doubled characters escape; with +0x54 the rest of the rectangle is filled with
  colour b. An unrenderable glyph ends the text.
- **Mouse**: a press on a visible item (from the last) fires `ClickOnText(i)`; the hover visits
  every item under the pointer and fires `MouseMoveIn(i)` on a change; the leave call fires
  `MouseMoveOut`.
- **Scroll zones** [hover 0x100086d0, timer 0x10007d50] (+0x74; only PAGE7's city description
  on the disc): the hover's position in ninths of the item's height sets the speed — rows 0, 1, 2:
  −v, −v/2, −v/5; rows 7, 8, 9: v/5, v/2, v (v = +0x78, at least ±1 except row 0 and 9); rows 3–6
  stop (`EndScrollText`). Starting: up only if the offset is negative (`ScrollTextUp`), down only
  while |offset| < +0x68 (`ScrollTextDown`); a 33 ms timer then subtracts the speed from the y
  offset, stopping at 0 or −(+0x68) with `EndScrollText`. Leaving the item stops it. `SetText`
  resets the offsets (not the timer); activation stops it. On PAGE7 the text is empty whenever
  the pointer is in the box (leaving a city clears it), so nothing visible moves.
- Checked against Wine started at the page (`WSM_FIRST_PAGE`): PAGE14 identical, 14_6_1_1's
  texts identical (`check.sh` step 12); PAGE7's city text and the pointer in its scroll zone
  identical (step 16).
- **Not ported** (logged): synchronised reading (sound marks); scripted scrolling (`StartScroll`
  …, unused); the editor.

## MultiBmp ("MultiBitmap") **[MultiBmp.dll]**

Host table 0x10007910 (+0x20 depth range 0x10002e62, +0x24 draw 0x10002ee5, +0x3c activate
0x100030ca, +0x48 button down 0x10003649, +0x4c up 0x10003735, +0x54 move 0x10003763, +0x58 leave
0x100038d1, +0x6c hit 0x10002dfb); methods `ShowBitmap(id, x, y, depth)` 0x100038fa,
`HideBitmap(id)` 0x10003a0d, `MoveTo(id, x, y, depth)` 0x10003a77. Events `MouseMoveIn(id)`,
`MouseMoveOut(id)`, `MouseClickOnDown(id, left, top, depth)`, `MouseClickOnUp(id)`.

- Item record (0xc0): +0x00 transparent, +0x04 transparent colour, +0x08 rectangle, +0x18 depth,
  +0x1c takes clicks, +0x20 hover events, +0x24 pixel-exact hits, +0x28 name, +0x34 offset of the
  picture in the page file (read when shown), +0x3c the picture while shown. Pictures are 8-bit,
  bottom-up, rows of ((u16 right − left) + 3) & ~3 bytes; blitted like BitmapHolder's (key 1000 =
  opaque when not transparent).
- Activate hides every picture. `ShowBitmap` loads, places and sets the depth only if the picture
  is hidden (a shown picture stays put); `MoveTo` acts on shown pictures only.
- Clicks/hover from the last item: shown, at the depth, inside, taking clicks (hover also needs
  +0x20); a pixel-exact transparent item ignores its transparent pixels.
- Checked against Wine started at 14_5_1_2: the full-screen picture identical.

## RegionHolder **[RegionHolder.dll]**

Host table 0x10009540 (+0x20 depth range 0x10002290, +0x24 draw 0x10002350, +0x3c activate
0x10002620, +0x48 button down 0x10002be0, +0x4c up 0x10002dc0, +0x50 double click (editor)
0x10003760, +0x54 move 0x10002ea0, +0x58 leave 0x10003730); methods 0x1000951c:
`EnableCreateRegions(depth, …, colour)` 0x10003950 (the 2nd–4th arguments are ignored),
`DisableCreateRegions` 0x100039c0, `PointInRegion(id, x, y, &r)` 0x100039e0,
`DeleteAllNewRegions` 0x10003a60, `DeleteRegion(id)` 0x10003b60 (run-time regions only; the count
stays), `OpenDynCreate(x, y, &id)` 0x10003c30, `MoveTo(x, y)` 0x10003cf0, `CloseDynCreate`
0x10003db0. Events `NewRegion(id)`, `MouseMoveIn`, `MouseMoveOut`, `MouseClickOnDown`,
`MouseClickOnUp`, `BeginCreateNewRegion(id)`.

- Region record (0x74): +0x08 depth, +0x0c outline shown, +0x10 hover events, +0x14 outline
  colour, +0x18 bounding rectangle; the polygon follows in the data (`CreatePolygonRgn`, WINDING).
  The 24 stored regions on the disc are hidden, without hover. Up to 50 regions.
- `PointInRegion`: inside the bounding rectangle and the polygon region (port: the pixel centre
  against the polygon, non-zero winding).
- Drawing: shown regions as closed polylines in their colour; the polyline being made at the
  creation depth in the creation colour. Lines [0x10006ea0]: length sqrt(dx² + dy²) in double,
  steps of dx/len and dy/len stored as floats, ⌊len⌋ + 1 pixels at truncated positions (x87 with
  53-bit precision = C doubles).
- Script polylines: `OpenDynCreate` starts one (`BeginCreateNewRegion(count)`), `MoveTo` adds
  points, `CloseDynCreate` makes the region (creation depth and colour, shown, hover events,
  bounding box with max + 1) and fires `NewRegion`. With the default creation depth 0 they are not
  drawn on the connect-the-dots pages (the page's depth range starts higher), as in Wine.
- Free-hand regions where `EnableCreateRegions` allows them: a press at the creation depth starts
  a polyline, each move adds a point; once its box exceeds 100 × 100 a move that comes back within
  10 pixels of an earlier point — after a point that was not near — closes the loop from that
  point on into a region (`NewRegion`); a release before that drops the line. Snap and minimum
  size come from the constructor (10, 100, 100). Clicks fire `MouseClickOnDown/Up` on the region
  under the pointer (from the last), hover `MouseMoveIn/Out` on regions with +0x10.
- Checked against Wine started at the page: 14_6_5_3 (eight dots clicked) and 14_1_1_4 (a loop
  drawn around tools: region made, judged and removed in both) identical outside animations.

## Panorama **[Panorama.dll]**

Host table 0x1000b2a0 (+0x20 depth range 0x100037db, +0x24 draw 0x10003846, +0x28 view rectangle
0x10003820, +0x3c activate 0x100039c4, +0x44 Serialize 0x10003a22, +0x48 button down 0x10003d88,
+0x4c up 0x10003dcc, +0x54 move 0x10003e51, +0x58 leave 0x10004006, +0x5c/+0x60 right button
down/up 0x10003d21/0x10003d65, +0x64/+0x68 key down/up 0x10003def/0x10003e2e, +0x6c hit rectangle
0x100037cf (never), +0x74 tick 0x10003f40); methods 0x1000b274: `OpenPanorama(n)` 0x100042bf,
`ClosePanorama(n)` 0x1000441d, `RemoveSprite(i)` 0x10004460, `StartSpriteAnimation(i)` 0x10004536,
`ResetSprite(i)` 0x10004679, `Enable`/`Disable` 0x1000475d/0x1000477b, `SetHorAngle(deg)`
0x10004578, `SetVertOffset(y)` 0x100045d3, `SetZoom(float)` 0x10004633. Events
`ClickOnPanorama(p)`, `ClickOnSprite(p, i)`, `SpriteEndAnimation(p, i)`, `ZoomIn(p)`, `ZoomOut(p)`,
`ZoomEnd()`, `MoveLeft/Right/Top/Bottom(p)`, `HorMoveEnd()`, `VertMoveEnd()`,
`SpriteMouseMoveIn(p, i)`, `SpriteMouseMoveOut()`. Used by the 15 `PAN_W*` pages (one panorama
each: 1064 × 399 image, view (32, 55)–(608, 435), curved, three looping opaque sparkle sprites).

- Panorama record (0x224): +0x00 image, +0x04/+0x08 size, +0x0c view rectangle, +0x1c depth,
  +0x20 sprite frame period (200 ms), +0x24 curvature radius, +0x28 curved, +0x2c zoomable, +0x30
  name, +0x3c/+0x40 zoom limits (float; 4.0 or 100.0, and 0.3), +0x44 a sprite click ends the
  press, +0x84 mouse mode (0 edge zones, 1 drag, 2 no zoom; 0 on the disc), +0x150 sprites, +0x21c
  spots (0x34 bytes; unused at run time). Sprite record (0x78): +0x00 screen rectangle (computed),
  +0x10 frames, +0x14/+0x18 transparent/key, +0x1c plays once, +0x20/+0x24 strip width/stride,
  +0x28/+0x2c frame size, +0x30 frame, +0x34/+0x38 position in the image, +0x3c initially visible,
  +0x4c visible, +0x58 animating, +0x5c takes the mouse.
- Activate(1) closes the panorama (and disables); `OpenPanorama` aligns the view (left to 8, width
  to 16 pixels), zoom 1, position 0, saves the image under each sprite and draws frame 0 **into the
  image**, enables. `ClosePanorama(n)` puts panorama n's saved pieces back and closes the current one.
- View [0x1000289c]: per screen row r (from the bottom: index h−1−r) a source row
  ((index · ⌊zoom·8192⌋) >> 13) + ⌊vpos⌋ (bottom-up, starting one row up), centre column
  ⌊w/2 · zoom + hpos⌋; to the right pixel j samples centre + ((j+1)·step >> 13), to the left
  centre − 1 − (j·step >> 13). Reads past a row end run into the next row (no wrap), as in the
  original. Row steps [0x100011ec]: curved: c = ⌊(H−2)/2⌋ − (⌊h/2⌋·zoom + vpos), k = c/R,
  step_i = ⌊(w − 2·i·k)/(w/zoom) · 8192⌋ (k summed); flat: ⌊zoom·8192⌋. The same routine clamps the
  zoom (limits; view at least 20 pixels; the view no taller than the image), wraps hpos into
  [0, W), keeps vpos in range (`VertMoveEnd` when it hits), applies the zoom anchor, and computes
  the sprites' screen rectangles (curved: through the row steps at the sprite's top and bottom).
- Motion (tick [0x10002575]): the velocities ease towards their targets by 2 per pass, then hpos
  += zoom·vh, vpos += zoom·vv, zoom ·= 1 + speed (±0.02 while zooming); every 200 ms each visible
  animated sprite in view has its saved piece put back and its next frame drawn — **one row lower
  in memory** than where Open saved and drew it (the renderer's image starts at row 1), as in the
  original. One-shot sprites stop at the last frame (`SpriteEndAnimation`).
- Mouse: the hover takes the pointer only over a visible mouse sprite (`SpriteMouseMoveIn`; the
  hover of other components is released first). Edge zones (mode 0): a quarter of the view on each
  side, speeds 16/8/1.5/0.5 horizontally and 8/4/1/0.5 vertically by sub-zone, `MoveLeft/Right`,
  `MoveTop/Bottom` (not at the limit) and `HorMoveEnd`/`VertMoveEnd` when leaving. A press at the
  panorama's depth is always taken while enabled; inside the view: `ClickOnPanorama`, then the
  sprite under it from the last (`ClickOnSprite`), else zoom in around the point (`ZoomIn`) until
  the release (`ZoomEnd`). The view never gets a right button down (WM_RBUTTONDOWN has no
  handler), so zooming out is by key only. Keys at the depth (always taken): arrows set speed 4,
  `Q`/`q` zoom in, `W`/`w` zoom out; the key up stops them.
- **Deviation:** the original steps the motion once per pass of its busy message loop (about every
  millisecond under Wine, machine-dependent); the port steps it every 30 ms.
- Checked against Wine started at PAN_W1: the view at open, after pans to two other centre columns
  (identical outside the animated sprites' frame phase) and zoomed in to the limit — identical.

## SynchroText **[SynchroText.dll]**

Host table 0x1000db28 (+0x20 depth range 0x10005854, +0x24 draw 0x100058d2, +0x3c activate
0x1000654a, +0x44 Serialize 0x10006cef, +0x48 button down 0x10006fe8, +0x4c up 0x10007163, +0x54
move 0x100072a7, +0x58 leave 0x100076a0, +0x6c hit rectangle 0x10005848 (never), +0x74 tick
0x10007799 → 0x10008281); methods 0x1000daec: `ShowText`/`HideText` 0x100088a6/0x100088e4,
`GetTextOffsets`/`SetTextOffsets` 0x1000891f/0x10008957, `GetTextHeight` 0x100089a0,
`MoveTextToPosition` 0x100089ce, `SetPosition` 0x10008a98, `PlayFromMarker(id, m)` 0x10008b6c,
`GetCurPlayMarker` 0x10008bca, `GetFirstVisibleMarker(id, &m)` 0x10008c04,
`SetPlaySoundParameters` 0x10008c3e, `StopPlay` 0x10008cfd, `EnableMouse`/`DisableMouse`
0x10008d12/0x10008d3e, `SetText` 0x10008d67. Events `LButtonDown/Up(id)`, `MouseMoveIn/Out(id)`,
`MouseMoveSelectIn/Out`, `LButtonSelectDown/Up` (selections), `StartPlaySound(id)`,
`PlayMarker(id, m)`, `EndPlaySound(id)`, `ScrollTextUp/Down(id)`, `EndScrollText(id)`. Used by the
eight `PAGE15E*` element pages (45 texts, read aloud; the page is reached from a panorama sprite,
which sets the page's globals — started directly the page stays empty, in the original too).

- Item record (0x298): +0x00 depth, +0x04 rectangle, +0x14 initially visible, +0x18 follows the
  reading, +0x1c scroll step (2), +0x20 scrolls under the mouse, +0x24 mouse initially on, +0x2c
  three colour sets of 12 bytes (transparent flag, text COLORREF, background COLORREF): plain,
  `[…]` selection, the segment being read; +0x50 visible, +0x54/+0x58 text offsets y/x, +0x1f0
  LOGFONTA (Arial −13, EASTEUROPE), +0x234 line height (16), +0x23c segment being read, +0x244
  sound, +0x248 scroll target, +0x24c scroll speed, +0x250 scroll limit, +0x254 mouse on, +0x258
  first visible marker. Sound record (0x74): +0x14 markers, +0x10 their sample positions, +0x2c
  samples, +0x30 compressed (MS-ADPCM, 22 050 Hz, all on the disc), +0x34 the markers' byte
  positions in the data.
- Drawing [0x100058d2]: GDI `ExtTextOutA` (clipped, transparent) through the page's DC, line by
  line from the rectangle's top left plus the offsets; `/` starts a segment (marker), the
  segment being read in its colours (red), the rest plain (dark red); `[n …]` selections (not on
  the disc). Colours map to the nearest palette entry. The port draws with the glyph renderer
  (raster.h), ink clipped to the rectangle only — identical to Wine on 15E1.
- `PlayFromMarker(id, m)`: stops a running sound (`EndPlaySound`), decodes from byte position m
  (block-aligned), `StartPlaySound`, the marker index brought to m, start time = now −
  ⌊sample(m) / 22.05⌋. Tick: sample position ⌊(now − start) · 22.05⌋; passing the next marker
  advances the segment (`PlayMarker(id, segment − 1)`) and follows it; at the sample count the
  sound stops (`EndPlaySound`, no segment highlighted). `GetFirstVisibleMarker`: the first marker
  on a line at or below the rectangle's top.
- Following [0x100077b7]: the segment's line is brought to the middle (half the height less a
  line): 3–6 lines below → speed −16 per pass, 0–2 lines → −1 − ⌊16 / (t/avg · 0.001)⌋ (t = ms to
  the next marker, avg = ms per pass) — effectively a jump — until the target; further below or
  above the top it jumps.
- Mouse: the hover takes the pointer over a visible, mouse-enabled item (`MouseMoveIn`); a press
  fires `LButtonDown` (the pages start/stop the reading). While not reading, the item's height in
  ninths sets a scroll speed (top: 2, 1, 1; bottom: −1, −1, −2), `ScrollTextUp/Down`, and
  `EndScrollText` at a limit (top: 0, bottom: −limit) or when leaving.
- **Deviation:** scrolling advances once per pass of the original's loop; the port steps it every
  30 ms (as Panorama).
- Checked against Wine (15E1, Barometr): the page, the reading at +24 s, after the reading
  (followed), scrolled to the bottom and back — identical.

## VirtualRealityHolder **[VirtualRealityHolder.dll]**

A grid world seen through a ray caster ("Virtual World Editor" in the authoring tool): the ten
`PAGE10M*` town pages (one world each, the page has no other component). Host table 0x1001acf0
(+0x20 depth range 0x1000f3e0, +0x24 draw 0x1000f4a0, +0x28 frame 0x1000f440, +0x3c activate
0x1000f770, +0x44 Serialize 0x1000fe20, +0x48 button down 0x10010b30, +0x4c up 0x10010bb0, +0x54
move 0x10010d20, +0x58 leave (nothing), +0x5c/+0x60 right button 0x10010a70/0x10010af0, +0x64 key
down 0x10010bf0, +0x68 key up 0x10010cb0, +0x6c hit rectangle 0x1000f040, +0x74 tick 0x1000f240);
methods at object +0x04 (table 0x1001aca8): `Open(i)` 0x100110d0, `Close` 0x100113b0, `Go`
0x10011410, `Back` 0x10011450, `left` 0x10011490, `right` 0x100114f0, `Stop` 0x10011550,
`SetSignalPoint(x, y)` 0x100115a0, `MoveToPosition(x, y, degrees)` 0x10011610, `ShowWorldMap`
0x100116c0, `HideWorldMap` 0x10011740; events at +0x08: `HotPoint(world, x, y)`, `Crash(world, x,
y)`, `Move(direction)`, `Rotate(direction)` (0 stop; 1 forward / left; 2 back / right).

- **World** (stream format in [formats/bdf.md](formats/bdf.md)): view rectangle (568 × 376 at
  37, 56 on all pages), map of bytes (0 empty; 1–99 cell types; 100–199 static objects; 200–253
  animated objects; 255 HotPoint cells, free to walk), 64-texel-wide textures (bottom row first,
  a transparent colour), cell types (four sides: texture and transparency; passable flag),
  objects (64 wide, a height, a kind 0–4, transparency, passable flag; animated ones have frames
  of the same size, advanced every tick), sky picture, ground colour, flat-wall colour, the
  projection constant K.
- **View** [0x100082b0], 6 angle steps per view column (N = 3408, a 60° view): the sky is copied
  from the picture at ⌊sky width / N · angle⌋, the lower half is the ground colour. Per column a
  LaMothe-style cast along both grid line families (float tables of tan, 1/tan, 64·tan, 64/tan,
  1/cos, 1/sin built with x87 `fptan`/`fcos`/`fsin` at 0.0003272 + i·2π/N, columns skipped at
  N/4−1, N/2−1, 3N/4−1); the nearer crossing is taken, up to 5 hits (a hit behind an opaque hit
  that is not taller is dropped), then drawn farthest first: height K/cos(column) / distance,
  texture step and row count from the view height, the transparent colour skipped. Cells without
  a texture are drawn flat. Objects are 64-wide panels placed in their cell by kind (0 through
  its middle, 1–4 along its sides **[guess from the arithmetic]**); the distance and texture
  column per kind and quadrant follow the original's arithmetic exactly (x87 at double precision,
  floats where it stores floats).
- **Tick** every 100 ms: animated objects advance a frame; turning adds ±speed to the angle;
  moving steps 16 units along the middle column (direction computed with 6.28 per circle, as the
  original); a blocked neighbour cell keeps the viewer 20 units from it and fires `Crash` once
  per contact; touching a HotPoint cell latches `HotPoint(world, column, row)`, fired at the end
  of the tick (the pages then close the world and open a task page).
- Mouse in the view (depth +0x04, world enabled +0x54): the left and right eighths turn (outer to
  inner: half width / 4, / 20, 1 step per tick; `Rotate`), the middle stops turning; a left press
  walks forward until the release (`Move(1)`, `Move(0)`). Keys (component pass, so on auto-repeat
  and at release): ← / → turn at half width / 10, ↑ / ↓ walk forward / back, released → stop.
  The player passes no right button to components, so the right-button walk back is unused.
- `MoveToPosition(x, y, d)`: centre of cell (x, y), angle ⌊N · (1/360) · d⌋ (the pages place the
  viewer at a stop this way when they open). Activation closes the world; `Close` stops drawing.
- Not ported (unused on the disc): the world map (`ShowWorldMap`, initially hidden on all pages),
  `SetSignalPoint`, the editor's label. **Deviation:** the port redraws the whole view; the
  original also redraws parts of it for other components' updates through clipped paths that
  are not ported.
- Checked against Wine: the opening view of all ten pages (each at the matching animation frame),
  walking on PAGE10M1 up to the HotPoint (task page `14_1_1_1`), turning among the transparent
  hedges of PAGE10M3 — identical.

## Not yet done

TransparentVideoHolder mouse events; Sound.dll details; EditBox movable segments and on-screen
keyboard (no page uses them).
