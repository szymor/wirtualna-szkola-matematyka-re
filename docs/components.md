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
non-transparent pixel when the phase is transparent and the image asks (+0x24).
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
  (keeps the size). `GetPixel`, `EnableDrag`, `DisableDrag` and dragging: not done yet.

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
- `ReleaseDirectSound()` / `CreateDirectSound()` close and reopen the device (PAGE1 releases it
  for the movie); sounds do not play while it is closed **[guess for what happens to playing
  buffers]**.
- The **Sound** class has the same methods plus `PlayExtern`/`PlayExternEx` and a
  `StartPlaySound` event, none of which any script uses; the port gives it AudioHolder's rules
  **[guess: Sound.dll not traced; loop flag assumed at record +0x00]**.

Port: a software mixer on the engine clock (DirectSound volume/pan/frequency), rendered 60 ms
ahead and handed to the front end; the movie soundtrack is a voice too.

## TransparentVideoHolder **[TransparentVideoHolder.dll]**

Per video (record +0x4e8…+0x564 at run time): depth +0x554 (initially +0x510), position
+0x54c/+0x550 (initially +0x508/+0x50c), "show last frame" +0x4e8 and "show first frame"
+0x4ec (initially +0x500/+0x504), finished +0x4f0.
- Draw [0x100067a0]: the playing video's picture; otherwise, if not finished and "show first",
  the stored first frame; if finished and "show last", the last picture. Transparent colour
  +0x74 only if +0x70.
- `Play(i, mode)` [0x10007490]: stops the current video (no event), resets the two "show"
  flags from their initial values and plays (frames every rec+0x7c ms, the soundtrack through
  DirectSound). The end of the video fires **`TheEnd(i)`**.
- `Stop()` [0x10007600]: stops and fires **`TheEnd(i)`**. `ResetVideo(i)`: Stop, then first frame
  shown, not finished. `ShowFirsLastVideoFrame(i)` / `HideFirsLastVideoFrame(i)` set / clear both
  flags. `MoveTo`, `SetDeep`, `GetPosition`, `GetDeep`.
- Open: the player object's exact timing (audio-driven or timer-driven, 0x10008cd0/0x10009730),
  the meaning of Play's second argument, mouse events.

## CVarStorage **[WSMatem.exe 0x42bf90…0x42c9f0]**

The user data file (`storage.OpenStorage("xxx.xxx")` on PAGE3), read whole into memory and
written back whole by `CloseStorage` (and, in the port, when the variable is freed **[guess: the
destructor closes]**). Sections are `[SectionOpen]<name>` … records … `[SectionClose]`; a record
is `u32` name length, name, `u32` size of the rest, `u32` type (script type number), `u32` count
(0 = scalar), data (4 bytes per number, `u32` length + bytes per string, 4 × `u32` per rectangle).
- `OpenSection(name)` compares only `strlen(name)` bytes after the marker (a **prefix match**:
  "Al" finds "Ala", leaving the cursor inside the name); a missing section is appended empty.
- `SaveVar(v)` replaces the record with the same name, type and count from the cursor up to the
  next marker, or inserts a new one at the cursor; `LoadVar(v)` reads it, or **clears the
  variable** if there is none. `CloseSection` puts the cursor at the start of the file;
  `DeleteSection(name)` removes a section; `EmptyStorage` empties the file.
- Port: files in the user's data directory (`SDL_GetPrefPath`), in memory for headless runs
  unless `--save DIR`; same format as the original's.

## Not yet done

EditBox and TextHolder (M6), RegionHolder, Panorama, MultiBmp, VirtualRealityHolder,
SynchroText; TransparentVideoHolder mouse events; Sound.dll details.
