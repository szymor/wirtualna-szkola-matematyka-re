# Guidelines for porting Windows 3.x / Windows 95 era CD-ROM applications

*Version 2026-11-28. This file is meant to be copied between projects. When a project improves it, or
confirms or disproves an item marked (unverified), record that here and carry the change back to the other
copies. Tool and API names (SDL3, Ghidra, Wine) were correct when written; check current documentation.*

Audience: AI models (and people) asked to reimplement a 1992–1999 Windows program, usually an
edutainment or multimedia title shipped on a CD, as a modern native application.

Scope: Windows 3.x (Win16, Win32s) and Windows 95/98 (Win32) programs. DOS and DOS-extended programs and
Mac-only titles need different tools, formats and timing rules and are not covered, although some habits
(§1, §3, §8, §9) carry over.

## Decisions that belong to the project owner

Ask, and write the answers into the plan, before building on any of them. This document gives defaults
and trade-offs, not answers:

- **Target platforms** (§6). Not every port needs to run everywhere.
- **Fidelity bar.** This document assumes pixel-identical output and exact behaviour. An owner may instead
  want "faithful, with enhancements" (widescreen, higher-resolution art, modern UI conveniences on by
  default). Which one changes the testing strategy and many §6 rules.
- **Language, libraries and build system.** C17 + SDL3 + CMake is what that port used, not a requirement.
- **Licence of the new code, packaging and release process** (§9).

## Rules that are not optional

1. Look for an existing open-source engine or extractor before writing one (§1).
2. Never commit or ship the original's assets, extracted data, screenshots or RE databases (§1, §9).
3. Reimplement from written-down rules; never translate decompiled code (§1).
4. Label every claim with its evidence: decoded from data, traced in code (with address), or observed (§1).
5. Code and data define behaviour; the running original only finds and confirms it. Never "fix" the port
   to match Wine (§1, §5).
6. A format is solved only when the parser consumes every byte, and two independent readers agree (§3).
7. Keep the original's logical resolution (in an indexed framebuffer, for palette-based titles); scale on
   presentation; never re-layout (§6).
8. Where sound and pictures play together, the audio clock is the master clock; never skip frames in
   picture state (§6).
9. Reproduce the original's input, cursors and quirks first; mark every convenience as a port addition (§6).
10. Every milestone ends with a comparison against the original (pixels, under the default fidelity bar),
    not "it compiles" (§8).
11. Write specs and notes alongside the code, and keep the analysis reproducible from the disc image (§9).

These guidelines come from a completed port of a 1996 Win16 multimedia title (C17 + SDL3, pixel-identical
to the original on a set of regression screens, packaged for Linux and Windows). Concrete numbers and names
below are illustrative examples from that kind of project, not facts about your title. Verify everything
against the title in front of you. Statements marked *(unverified)* are general background knowledge that
was not tested in that port.

---

## 1. Core strategy

1. **Check whether an open-source engine already covers the title** before starting from scratch:
   ScummVM (which has engines for Director and several edutainment runtimes), existing extractors and
   format documentation. Prefer extending an existing engine to writing a new one.
2. **Reimplement from format specs. Do not translate decompiled code.** Decompiled 16-bit C++ is noisy
   and hard to verify. Use the disassembly to *learn rules* (what a flag means, how a scroll bar rounds),
   write each rule down, then write fresh code. (The same holds for code compiled from C, Pascal or
   Visual Basic.)
3. **Many such titles are a generic engine plus a data file.** The executable is often a runtime for an
   authoring tool, and the CD holds media plus one compiled scene/page database. If you decode the
   database completely, the engine becomes a small interpreter over it. The EXE may contain an entire
   authoring suite (parser, compiler, property editor, expression evaluator) that the port does not need.
4. **Never ship or commit the original's assets.** The port reads the user's own CD image or an
   extracted folder at run time. The repository holds code, specs and tools only. Git-ignore the ISO,
   extracted data, reference screenshots and the reverse-engineering database. Load UI bitmaps, cursors
   and palettes from the user's EXE at run time instead of extracting them into the repo. (The legality of
   reverse engineering for interoperability depends on the jurisdiction; that question is the project
   owner's, not yours.)
5. **Label every claim about the original with how you know it:** *decoded from data* (checked
   byte-exact), *traced in code* (cite the function address), or *observed in the running original*
   (cite how). Mark everything else "unconfirmed". This habit prevents wrong guesses from becoming code.
6. **Evidence hierarchy: runtime observation never defines a feature by itself.** A behaviour is
   implemented from what the data and the code say (static analysis). Observing the running original
   is used to *find out what to look for* and to *check* a finished rule, not to be its source.
   Reasons: the observation environment (Wine, a headless harness) has artefacts of its own; a run only
   covers the paths you exercised and cannot show unused branches or error paths; "nothing happened"
   within a time window is weak evidence; and a harness bug can look like original behaviour. Treat a
   feature as understood only when code or data explains it *and* an observation agrees. When they
   disagree, investigate (the decompiler may be wrong, or the environment) instead of defaulting to one
   side, and record environment-only effects as such. The reverse also holds: static analysis of
   16-bit code is error-prone, and some facts are easiest to pin down in data or pixels (layout offsets,
   painted chrome), so never skip the verification step either.
7. **Work in phases and write the spec alongside the code, never after it:** inventory → file formats →
   static analysis → dynamic analysis → implementation milestones → regression harness. The phases
   overlap (set up the running original early, §5), but each milestone ends with a check against the
   original, not just "it compiles".

## 2. Phase 1: inventory the disc

- **Image the disc in a format that keeps everything.** A plain `.iso` holds only the first data track.
  Many titles are **mixed-mode** discs with Red Book audio tracks (music played through MCI `cdaudio`);
  for those make a BIN/CUE (or rip the audio tracks separately) and check the TOC. **Hybrid Mac/PC discs**
  carry an HFS partition too; the Windows side is usually ISO 9660, but note it. Extract the data track
  with 7-Zip (or mount it read-only).
- Generate a **manifest** (path, size, extension, hash) with a script and commit the script and manifest,
  not the files. Record which **pressing/version** you have (volume label, EXE version resource, hashes);
  other language versions and re-releases often differ in data and code.
- Identify every file type before writing code. Expect Windows BMP/DIB, WAV, MIDI, AVI, proprietary
  animation and database formats, and installer leftovers.
- **Separate content from redistributables and installer noise.** Typical noise: `SETUP.EXE`, MS Setup 3.x
  scripts (`SETUP.LST`, `SETUP.INF`), `AUTORUN.INF`, WinG, Video for Windows, OLE2, CTL3D, MSACM, runtime
  DLLs (`VBRUN*.DLL`, C runtimes), video drivers, uninstallers, `.WRI` readmes. Files compressed with
  `COMPRESS.EXE` use **SZDD** (7-Zip opens it) or **KWAJ** (7-Zip does not; libmspack does). Names ending in
  `_` (`FOO.DL_`) are the usual sign. Check the EXE's import table to prove you do not need them.
- Decode the **file naming scheme**, if there is one. Eight-character DOS names often encode where and how
  a file is used (in that port, `AIRP0M1A.ANI` = subject AIRP, page 0, role M, item 1, animation). Cross-check against the
  database: every referenced file must exist, and every unreferenced file is either referenced from the EXE
  or a leftover. Explain each unreferenced file individually.
- Determine the **text codepage** (Windows ANSI: Central European CP1250, Western CP1252, Cyrillic CP1251, …;
  data inherited from DOS tools may be CP852/CP437 or a national encoding). Convert to UTF-8 at the
  boundary; keep the original bytes where sorting or hashing depends on them.
- Expect **damaged files on the disc**. A file that fails in both your decoder and an independent
  reference is a data fact, not a bug.

## 3. Phase 2: file formats

### Habits that worked

- **Write a reference reader in Python first, then the C (or target-language) reader, and diff their
  dumps.** The Python version is quick to change while you are still learning the format. The second
  version is a line-by-line port. Both emit a *canonical text dump*, and `cmp` must report no difference
  over the whole disc. Where a third-party decoder exists (e.g. Pillow for DIB), compare against that too.
- **A parser must consume its input exactly.** If a section "mostly" parses, a field is wrong somewhere.
  Walking a section to exactly the next section's start, and consuming every record to its last byte, is
  the acceptance test for "format solved".
- **Check redundant fields against each other.** Record sizes against bitmap headers, counts against
  offsets, and so on.
- Keep unknown fields **named by position**, assert that they are constant, and leave them alone if the
  port does not need them. Do not invent meanings.
- Learn layouts by comparing several records side by side, not by studying one.
- Write each format up in its own spec document (header table, chunk table, compositing and timing rules,
  port notes, known-bad files).

### Formats you will meet

| Format | Notes |
|---|---|
| DIB / BMP | Mostly 8-bit, uncompressed or **RLE8** (Win95 titles may also use 16/24-bit). Library loaders often mishandle RLE8 or decode to RGB, losing the indices. Write your own decoder (~100 lines). Compressed DIBs are always bottom-up (a negative height is only valid for uncompressed ones). Pixels skipped by delta/end-of-line/end-of-bitmap codes are undefined by the format: decoding into a fresh buffer gives index 0, but if the original drew the RLE straight onto the screen they show what was underneath, so check how the original blitted it. Also expect stray RLE4 files, `biClrUsed = 0` meaning "2^bpp colours", and the old 12-byte OS/2 `BITMAPCOREHEADER` with 3-byte palette entries. |
| Palette | Titles using **WinG** or the Win 3.x palette manager often share one *identity palette*: 20 static system colours reserved at both ends (indices 0–9 and 246–255), art in 10–245. Hash the palettes of all bitmaps. If identical, **keep an 8-bit indexed framebuffer with one global palette** and convert to RGBA only when presenting. If they differ, the original switched palettes, so keep per-bitmap palettes and decide explicitly how to treat fades. An indexed framebuffer also makes palette animation (`AnimatePalette`, colour cycling) trivial. |
| WAV | Often 8-bit PCM at 11.025/22.05 kHz or MS-ADPCM / IMA-ADPCM. SDL's WAV loader decodes all of these, so no ACM reimplementation is needed. |
| MIDI | Standard MIDI files, sometimes wrapped in RIFF `RMID` (`.RMI`). Playback needs an embedded synth and a deliberate choice of sound; see "Music (MIDI)" in §6. |
| Proprietary animation | Look for a magic string, frame count, fps, a chunk list, dirty rectangles, byte-level RLE, and interleaved audio. Check whether audio is **stored ahead of the pictures** it belongs to (it was in that port). Determine whether frames are opaque pastes or deltas/XORs, and whether a colour key is ever used. |
| Compiled scene/page databases | **May be big-endian even on x86** (a Mac-hosted authoring tool; Director's `RIFX` vs `XFIR` is the classic case). Layouts vary per engine; the one in that port was header strings, a **string pool** (1-based indices, 0 = none, interned strings), a template/layout section, an index table, an offset table, then records read on demand. Look for the same building blocks elsewhere. Object references are often indices into the offset table, separate from each object's own numeric *id*; keep these number spaces apart in code. |
| NE (Win16) resources | Bitmaps, cursors, icons, dialogs, menus, string tables, version info and custom resource types can be read from the EXE without running it (`wrestool` from icoutils lists them). Bitmaps are stored as DIB data without a `BITMAPFILEHEADER`; cursors carry a hotspot before the image. There is no standard palette resource type: palettes come from a bitmap's colour table or a custom/`RCDATA` resource. The string tables reveal the engine's whole feature set, including features the title never uses. PE (Win32) resources use a different container but the same resource types. |
| AVI / QuickTime | AVI of the era is Cinepak, Indeo, Microsoft Video 1 or RLE; QuickTime for Windows movies are usually Cinepak or Apple Video. ffmpeg decodes all of them. Decode at run time or transcode on the user's machine, never ship transcodes, and check ffmpeg's licence configuration (LGPL vs GPL) before linking it. *(unverified for a specific title)* |

### Reading the CD image

- Write a small **virtual file system** with two back ends, an ISO 9660 image and a plain directory.
  Case-insensitive lookup, accept both `/` and `\`, strip the `;1` version suffix and the trailing `.` of
  extensionless names (`README.;1`), list names in sorted upper case. A minimal ISO 9660 reader is ~100
  lines. Add Joliet only if long names appear. If you accept BIN images, handle 2352-byte raw sectors (user
  data at offset 16 in Mode 1) as well as 2048-byte ones.
- Read whole files into memory. Even multi-MB animations are fine today, so the original's streaming code
  can be dropped.
- Remember the data path in a small settings file under `SDL_GetPrefPath()`; show a file dialog on first
  run. User data the original kept in `WIN.INI`, its own INI or the Windows directory (bookmarks, scores,
  notes) goes there too.
- **On Android and iOS (if targeted) there is no plain path to the user's files.** Let the user pick the
  image with the system file picker (SDL3's file dialog; check that your SDL version supports it on that platform), read it
  through `SDL_IOStream`, and keep the granted access, e.g. Android's persistable URI permission, so the
  picker isn't shown every launch. Seek within the image instead of copying it into app storage. Copying is
  only a fallback, since a disc image is hundreds of MB.

## 4. Phase 3: static analysis of the EXE

That port used Ghidra (optionally through an MCP bridge); IDA or Binary Ninja work too. What mattered:

- **Win16 NE needs set-up or the decompiler drops call arguments.** Enable *Decompiler Parameter ID*, set
  the default prototype to the program's calling convention (in that port `__cdecl16far`, typical of
  large-model Microsoft C; Windows API functions and exported callbacks are Pascal convention, callee pops
  arguments), enable *Stack.Create Param Variables*, and re-run analysis. Define the compiler's stack probe
  (`_chkstk`; recognise it by "AX = frame size") as `void(void)`. Name imports of private DLLs from Wine's
  `.spec` files (e.g. WinG); Win16 imports are often by ordinal only. Expect: 32-bit returns appearing as
  `in_DX` (the result is DX:AX), C++ virtual calls as `(*(code*)*p)()`, and pushed segment values
  decompiling as bogus string offsets. List vtables after applying segment fixups.
- **Start from strings, not from the entry point.** Class names, event names, action names, error messages
  and INI keys give you the engine's vocabulary. Look for name tables: in that port, an enum name table in
  the data segment, filled into globals by one function, named every constructor and vtable. Plain `strings` misses text in a
  non-ASCII codepage; use `strings -e S` or a codepage-aware script.
- **Extract rules for just the features the port needs.** For each feature (click handling, scroll bar,
  animation control, page change), find the handler, copy its *rules* into a note (rounding, thresholds,
  timers, order of side effects) and cite the address. Examples worth capturing: thumb position
  `round(pos·span/range)`, page step `trunc(rows × 0.9)`, auto-repeat after 300 ms then every 100 ms only
  while the pointer stays on the pressed part, "select the first entry whose key ≥ typed text".
- **Timer constants are not the effective timing.** On Windows 3.x `SetTimer` and `GetTickCount` tick at
  about 55 ms (18.2 Hz), so a 100 ms timer really fired every ~110 ms and anything shorter ran at 55 ms.
  Win95 is finer but still coarse unless the program used `timeGetTime`/`timeBeginPeriod`. Decide
  explicitly whether the port reproduces the nominal or the effective period. *(general knowledge, verify)*
- **Find what the EXE does that the data does not say:** hard-coded file names, UI the program paints itself
  (pop-up title strips, drop shadows), controls drawn from EXE bitmaps, keyboard handling (possibly none),
  random choices (see §8). Pure data decoding misses all of these.
- **Skip dead code:** authoring tools, property dialogs, CD-drive checks, copy protection, effects no page
  uses. Record in one line that they exist, and state what you did not trace.
- **Document the transition/effect table even if unused**, and record whether any page actually triggers
  one (check the data, then confirm with recordings).

## 5. Phase 4: dynamic analysis, the original as an oracle

Do this early, but remember its role (§1, item 6): it generates hypotheses for static analysis and
verifies its results. It does not define features by itself. It is what makes the port trustworthy only
when paired with rules traced to code or data.

- **Pick the environment for your host.** 64-bit Windows cannot run Win16 programs at all; there, use
  otvdm (winevdm) or an emulator. Win32 titles often run natively, with compatibility quirks of their own.
  The scripted set-up below is for a Linux host, which is the easiest to automate.
- **Run the original under Wine, headless:** Xvfb + a dedicated Wine prefix + `xdotool` for input +
  ImageMagick `import -window root` for screenshots. Win16 programs need a Wine build that can run 16-bit
  code (a 32-bit-capable build; check that your distribution's WoW64 mode supports Win16 before writing
  scripts). Loop-mount the image (or point at the extracted folder) and map it as a drive of type CD-ROM in
  the prefix; some titles check the drive type or volume label. Install native copies of the era's runtime
  DLLs (WinG etc.) from the CD if needed. Make the set-up script idempotent.
- **Keep a second oracle for disputes.** When Wine and the code disagree, run the title on real Windows
  3.1/95 in an emulator (86Box, PCem, DOSBox-X, QEMU) with the era's drivers. It is slower to script but has
  none of Wine's artefacts.
- **Wine differs from Windows** in non-client area size, caption/frame system colours and the default window
  background brush. Record each difference as a known Wine difference and *mask it in comparisons*; never
  "fix" the port to match it. Use `WINEDEBUG` channels (`+relay`, `+win`, `+file`, and the multimedia
  channels such as `+mmsys`/`+winmm`; names vary between Wine versions) to see what the program asked the OS
  for: window styles, `waveOut` calls, file opens. Sound under Xvfb is hard to check, so use the trace.
- **Prove data-derived predictions by pixel matching:** screenshot, then search for the decoded bitmap at
  the predicted offset. Layout facts (offsets, strip heights, shadow widths) should be confirmed this way,
  not taken from reading code alone.
- **Record frame sequences** to learn timing, transitions and whether anything animates at idle. Use a real
  screen recorder (`ffmpeg -f x11grab`) at well above the animation's frame rate (25 fps is the minimum for
  10–12 fps content); a loop of screenshot commands cannot hold a steady rate.
- **Use the relay trace to learn which files open and when** (pre-loading, idle behaviour).
- **Distrust your own harness first.** A "first click is swallowed" finding was the harness clicking during
  a credits animation. Wait on screen content (match a bitmap), not on fixed sleeps.
- Some observations are Wine artefacts (frame skipping, one-off blank windows). Do not reproduce them;
  record them as Wine-only.

## 6. Phase 5: port architecture

### Language, layout, build

- **C17 + SDL3 + CMake** is what that port used and a good baseline if the owner has no preference (C++,
  Rust or another stack works equally well with the rest of this document): SDL3 is the only required dependency; add SDL3_ttf only if the
  program draws runtime text, and a video decoder or MIDI synth only if the title needs one. Prefer
  vendored source compiled into the port over shared libraries; that keeps mobile and WebAssembly builds
  on the same code path. It builds on Linux and Windows (MinGW-w64 cross build); macOS should work but was
  not tested in that port.
- **The target platforms are the project owner's decision, not yours.** Not every port needs to run
  everywhere; a Linux-and-Windows port is a complete port. Ask which platforms are wanted, write the
  answer into the plan, and don't add targets, build jobs or platform code nobody asked for. The mobile
  and web advice in this document applies only when those platforms are on that list.
- **If mobile or web may come later, plan for them cheaply: adopt their constraints but not their
  compromises.** From the first milestone: a non-blocking engine step, a VFS with ranged reads, vendored
  source instead of shared libraries, a thin platform layer, no core dependence on threads. Start the
  actual mobile and web builds only once the desktop port matches the original (an early Emscripten build
  in CI catches non-portable dependencies cheaply). Watch for these:
  - Modal waits become state machines that no longer read like the disassembly; name the states after the
    original's steps and cite addresses.
  - Touch has no hover, while the originals rely on it (cursor changes, pressed-while-over rules). Keep
    exact mouse semantics in the core and map touch onto them in the front end; never enlarge hit areas
    or change hit testing in the core.
  - Platform limits (small SoundFont, no threads, touch-sized UI) must not become desktop defaults. Record
    any per-platform choice, and know that each one is another thing to test.
  - Keep the pixel regression suite on the desktop build; platform layers should be thin enough not to
    need one of their own.
- **Split a headless core from the front end** from the first milestone. The core (VFS, format readers,
  codepage conversion, byte readers) has no window. A command-line tool links only the core, for checks and
  dumps in CI. The player adds platform, UI, engine and audio.
- **Suggested layout:** `vfs/` (the CD), `formats/` (one reader per format), `platform/` (screen, settings),
  `engine/` (game logic, animation player), `ui/` (fonts, widgets), `text/` (codepage), `util/` (endian
  readers), a tool executable (checks/dumps), a viewer mode, and `tools/` for Python reference readers and
  the regression harness.
- **Build a viewer mode early** that shows any bitmap or animation by name. It is the cheapest way to test
  decoders and later helps explain engine bugs.
- Compile with `-Wall -Wextra -Wpedantic -Wshadow`. Use explicit big/little-endian readers; no packed-struct
  casts, no assumptions about host byte order or alignment.
- Treat input as untrusted: the data is decades old and may be damaged. Bounds-check every offset and
  length, and fail with a message, not a crash. Add a **self-test** that checks every cross-reference in
  the data and opens every page and pop-up through the engine.

### Display

- **Keep the original's logical resolution (typically 640×480) and scale on presentation.** For
  palette-based titles keep it in an indexed framebuffer; 16/24-bit titles use RGB throughout. Scale with
  `SDL_SetRenderLogicalPresentation`, offer integer and smooth scaling, and never re-layout.
  Map mouse positions back to logical coordinates (`SDL_ConvertEventToRenderCoordinates`) before hit
  testing.
- **The visible area may be smaller than the nominal screen.** A 640×480 Win3.x window includes caption and
  border, so the client area may be smaller (e.g. 638×459). Derive it from the window-creation code
  (`GetSystemMetrics(SM_CYCAPTION)`, `MoveWindow`) and the layout data, and show only that.
- **Reproduce what the program painted itself using system colours.** Pop-up title bars, system-menu boxes
  and frames were often drawn from `GetSysColor`. Fix them to the era's default scheme (Windows 3.1: navy
  active caption, white inactive caption, black frame) and record it as a decision. Win95 titles use the
  3D look (face 0xC0C0C0, shadow 0x808080, highlight white, dark shadow black); take exact pixels from code
  or screenshots. *(Win95 colour values: general knowledge, verify.)*
- **Drop shadows, bevels and dithers usually come from GDI raster ops** (`PatBlt`/`BitBlt` with a pattern
  brush). Reproduce them per pixel: e.g. ROP `0x00A000C9` (DPa, destination AND pattern) with an 8×8
  checker brush gives black on every other pixel with the picture showing through the rest. The checker's
  phase follows the brush origin (`SetBrushOrg`, window-relative by default), so check which pixels are
  black, not just how many.
- **Transitions (wipes, dissolves, palette fades) are only needed if the data uses them and a recording
  shows them.** Instant switching is faithful when none occur.
- Under the default fidelity bar, pixel-identical output is the aim: a better scaler is fine; changing the
  picture is not. If the owner chose enhancements, implement them as switchable layers over the exact
  picture, so the regression suite can still run against the original.

### Mouse cursors

Titles of the era almost always replaced the arrow: a pointing hand over hotspots, a custom arrow,
a themed pointer, a wait cursor while loading. Treat the cursor as part of the picture.

- **Find every cursor and where it comes from.** Sources are `RT_CURSOR`/`RT_GROUP_CURSOR` resources in the
  EXE or a DLL, loose `.CUR` (and on Win95 `.ANI`) files on the disc, and cursors built at run time with
  `CreateCursor`. Trace every `LoadCursor`/`SetCursor` call and the `WM_SETCURSOR` handler (or the window
  class's `hCursor`) to learn **when** each is shown: per hotspot, per object class, a data flag, a
  hard-coded rule in the EXE, during media playback, during loading.
- **Decode the AND/XOR masks exactly.** Win 3.x cursors are monochrome 32×32 with a hotspot. AND=0/XOR=0 is
  black, AND=0/XOR=1 white, AND=1/XOR=0 transparent, and **AND=1/XOR=1 inverts the screen** underneath (the
  I-beam and many custom cursors use it). A colour cursor cannot show inversion, so if any cursor uses it,
  draw the cursor into the frame yourself, applied to the indexed or RGB pixels, instead of using an
  `SDL_Cursor`. Win95 adds colour cursors (an XOR colour bitmap plus an AND mask) and RIFF `ACON` animated
  cursors with per-frame rates. Don't confuse those with a title's own `.ANI` animation format.
- **Animated or changing cursors in Win16 programs were done by hand** (a timer calling `SetCursor` with
  the next frame). That timing belongs to the 55 ms tick (§4).
- **Visibility and position:** check for `ShowCursor(FALSE)` during full-screen video or intros,
  `ClipCursor`, and `SetCursorPos` (some titles warp the pointer). Reproduce hiding; reproduce warping
  only inside the port's own window, never by moving the system pointer behind the user's back.
- **Wait cursors:** the hourglass during loading is usually not needed on a modern machine. Showing it for a
  frame is noise, so either drop it as a recorded decision or show it only after a delay.
- **Scaling:** hardware cursors do not scale with the logical presentation, so a 32×32 cursor looks tiny at
  3× scale. Either draw the cursor into the frame (the simplest way to get pixel-identical output and
  inversion) or rebuild the `SDL_Cursor` at the current integer scale with nearest-neighbour sampling, and
  scale the hotspot with it. Drawing it yourself adds a frame of latency, so present on mouse motion.
- **Testing:** headless screenshots of the original usually don't capture the cursor. Check cursor shape
  and hotspot-dependent switching by tracing the `SetCursor` calls, and compare screenshots with the cursor
  hidden on both sides.

### Event/object model

This subsection assumes a page-and-hotspot engine (most edutainment). Games with their own game loop need
the same discipline (recreate the original's model, keep its names, find its ordering rules), with
different objects.

- Recreate the **object model of the data** instead of inventing your own: pages, panels, pop-ups, children
  with classes, hotspot rectangles, events (click, finish, open, …) and actions (open page, change page,
  play sound, play animation, back, close). Keep the original names in code and comments so specs and
  code line up. Parse object records lazily if the original does and the order of side effects depends on
  it; otherwise eager parsing is fine.
- The engine loop is small: **object store → page + pop-up stack → hit test → event → actions → media**.
  Ordering rules matter (§7). Write it as one non-blocking step per frame (SDL3 main callbacks) with no
  waiting loops inside; the web and mobile ports require it, and it makes test-driving easy.
- **Pop-ups are often a stack of panels.** In that port, a click outside the top pop-up closed pop-ups down
  the stack until the click landed inside one, then ran normally. Distinguish "open in a new window"
  (stacks) from "change page in the open window of the same template" (replaces in place), and record
  window-ownership rules.
- **History/Back:** find the original's rule. In that port: record the base page after each change, skip
  repeats, never record pop-ups.
- **Context-dependent navigation often lives in the data.** A button's target may depend on the current
  page's link list, and the button's *position* in a template id list may select its behaviour. Look for
  such indirections when something "behaves differently on different pages".
- **Index and search screens:** reproduce the sort key and collation, not `strcmp` on codepage bytes. Polish
  order, for example, is `a ą b c ć d e ę f g h i j k l ł m n ń o ó p q r s ś t u v w x y z ź ż`; that port
  also put punctuation first, by code point. If the shipped table is already sorted under your key (zero
  inversions), that is a free test.
- **Input:** reproduce the original exactly first. Add conveniences (Esc, Backspace = Back, F11 fullscreen)
  as clearly marked port additions. Many titles had no keyboard support at all.

### Audio and animation

- **Make the audio clock the master clock.** Queue PCM into an `SDL_AudioStream` and derive the frame from
  the sample frames actually played: `played = submitted − SDL_GetAudioStreamQueued() − device_latency`
  (all in sample frames), then show frame `floor(played × fps / rate)`. Sound and picture stay in sync on
  any machine. If there is less audio than pictures, continue on wall time after the sound drains. Support
  pause/resume (the clock stands still).
- Apply every dirty-rectangle frame in order. Never skip frames in the *picture state*; only presentation
  may lag.
- **Do not interpolate or cross-fade by default.** Hand-drawn 8-bit art at a low frame rate with dithering
  looks worse interpolated. Offer it only as an off-by-default option.
- **One medium at a time** is common in 16-bit titles (a single `waveOut` device, often not shareable).
  Check; if true you need no mixer. Red Book CD audio was a separate channel that could play alongside it.
- **Decide what an animation leaves behind when it ends or is stopped** (window repainted without it, or
  last frame kept). This is easiest to find by pixel comparison.
- **Transparency:** check whether any animation really uses its colour-key mode. If frames match an opaque
  decode pixel for pixel, draw opaque.

### Music (MIDI)

*(Mostly general knowledge, not tested in that port.)*

- **Embed the synth; don't ship renders.** Few machines today have a usable system MIDI synth, so render
  in-process into the same `SDL_AudioStream` as the WAVs. Don't ship pre-rendered OGG/MP3: they are
  derivatives of the copyrighted music, and rendering on the user's machine still needs a synth. Keep
  MIDI-level control: the original may stop, loop (usually by replaying on `MM_MCINOTIFY`), seek, or act at
  MIDI positions.
- **Compile the synth in; add no shared libraries.** A synth that is plain C/C++ source, vendored and built
  with the port, only turns MIDI events into samples and touches no platform API. It then runs unchanged
  wherever SDL3 runs (Linux, Windows, macOS, Android, iOS, WebAssembly). Avoid platform MIDI services: on
  Android, `android.media.midi` is device I/O with no synth, and the built-in `MediaPlayer` MIDI playback
  offers no real-time control. AVFoundation's sampler is Apple-only.
- **Choosing the synth:**
  - *TinySoundFont* (single header, MIT): the default. It covers sample playback, envelopes, vibrato,
    low-pass filter, pan and pitch bend, and is deterministic, with no threads or I/O of its own. It has
    no reverb or chorus, only partial modulator support, no SysEx, and probably no SF3. The port supplies
    the MIDI glue: bank select, drums on channel 10 (bank 128), pitch-bend range via RPN 0, sustain,
    all-notes-off on stop, reset-all-controllers. Test that glue against the reference parser.
  - *OPL3 FM emulation* (ymfm, BSD-3; Nuked-OPL3 or libADLMIDI, LGPL): no SoundFont, only a bank of a
    few KB. Nuked-OPL3 is cycle-accurate and costs much more CPU; ymfm is lighter.
  - *FluidSynth* (LGPL 2.1): a complete SF2 implementation with modulators, reverb, chorus, SF3 and some
    GS/XG SysEx. It is much heavier to build (especially for mobile), and static LGPL linking obliges you
    to let users relink. Rarely worth it for this music.
  - Put the synth behind a small interface of the port's own (note on/off, controller, program, render
    N frames) so it can be swapped per platform or per decision. The SoundFont matters more than the
    synth: TinySoundFont with a good SoundFont beats FluidSynth with a poor one.
- **Effects, only if the target sound had them.** FM cards had none; Sound Canvas, AWE32 and XG modules
  had reverb and chorus, driven by CC91 (reverb send) and CC93 (chorus send), with GS defaulting reverb
  send to 40. Effects need no full synth: they are post-processing in the port's own code.
  - Reverb: *Freeverb* (Jezar's original is public domain; FluidSynth's reverb derives from it), a few
    hundred lines of comb and all-pass filters. Small single-file derivatives exist; check their licences.
  - Chorus: one or two delay lines modulated by an LFO, mixed with the dry signal (~50 lines).
  - Per-channel sends: the synth must mix each voice into a dry bus plus reverb and chorus buses weighted
    by its channel's CC91/CC93. TinySoundFont mixes everything into one buffer, so patch the vendored
    header to add the send buses (a small change, allowed by its licence and kept in the repo), or, as an
    approximation, apply one global reverb at a fixed level.
  - These effects approximate a card's sound; they don't reproduce it. Choose the parameters by ear
    against the target, record them as a decision, and keep effects optional.
- **Mobile (if it is a target):** the SoundFont, not the synth, is the problem. Good GM SoundFonts are
  30–150 MB, inflate the app, and TinySoundFont holds the whole file in RAM. Use a mid-size SoundFont or an optional download
  the user confirms. Cap polyphony (32–64 voices is plenty for this music) and read the file through SDL's
  file functions (which also read Android assets). OPL emulation, with no SoundFont and authentic Sound
  Blaster sound, is a strong default on mobile; record the per-platform choice.
- **There is no single original sound.** The Windows MIDI Mapper sent the music to whatever the user's
  card had: OPL2/OPL3 FM on most Sound Blaster–class cards, wavetable on AWE32, Gravis or Roland/Yamaha
  modules. Composers often wrote on a Roland Sound Canvas (GS). So "fidelity" means picking a target and
  recording the decision:
  - *What most users heard:* OPL3 FM emulation (e.g. libADLMIDI on Nuked-OPL3). It needs no SoundFont,
    but instrument banks have a provenance of their own (many were extracted from games); prefer one
    whose origin and licence are clear, ideally the Windows FM driver's patch set if your library has it.
  - *What the composer probably intended:* a General MIDI/GS SoundFont (e.g. TinySoundFont, MIT, single
    header).
  - Find clues in the data: GS reset SysEx (`F0 41 10 42 12 40 00 7F 00 41 F7`) or XG reset
    (`F0 43 10 4C 00 00 7E 00 F7`) at the start of the files, MPC dual-format channel layout (FM was
    expected), and readme or box text ("Sound Blaster", "MPC Level 2", "General MIDI").
- **Shipping a SoundFont is fine if its licence allows it.** It is not the title's content. Use one that
  is explicitly redistributable, e.g. FluidR3_GM (MIT) or GeneralUser GS (permissive licence; check its
  terms), put its licence and attribution in the package, and never bundle SoundFonts made from sampled
  commercial hardware (most "SC-55" SoundFonts) or emulators that need copyrighted ROMs. Mind the size:
  good GM SoundFonts run to 30–150 MB. A compressed SF3 helps only if your synth reads it. Small ones
  (a few MB) sound noticeably worse.
- **Let the user override it:** a setting for their own `.sf2`, and optionally a backend that sends to a
  system or hardware MIDI port for people who own a Sound Canvas. Both are port additions; the default
  must work with nothing installed. Never download a SoundFont at run time without the user's consent.
- **MPC dual-format files** carry the same music twice, "extended" on channels 1–10 (drums on 10) and
  "base level" on 13–16 (drums on 16). Play only one set, matching the synth you chose, or every note
  doubles.
- **Test the sequencer, not the sound.** Audio from different synths can't be compared like pixels.
  Compare the port's event stream (note on/off, controllers, tempo changes, timing in ticks and
  milliseconds) with a reference parser (e.g. Python `mido`), including running status, SMF type 0/1,
  tempo maps and `RMID` wrappers. Give music its own volume setting: the MIDI-to-WAV balance varied by card.

### Text

- **Find out how much text is drawn at run time.** In that port, article text was baked into bitmaps and
  runtime text existed only in UI widgets. If the title lays out its body text at run time, text becomes
  a major work item: GDI metrics, line breaking, justification, character spacing and codepage-specific
  glyphs all have to match, so budget for it.
- For runtime text, use SDL3_ttf with the named
  font if installed, otherwise a **metric-compatible free font**: Times New Roman → Liberation Serif / Tinos;
  Arial → Liberation Sans / Arimo; Courier New → Liberation Mono / Cousine. Take row heights and layout from
  the data, not the font. Expect glyph differences and document them.
- **Era rendering was not antialiased.** Win 3.x drew TrueType text in one colour without smoothing, so
  render without antialiasing (`TTF_RenderText_Solid` or equivalent) to match. System UI fonts (System, MS
  Sans Serif) were raster `.FON` bitmap fonts with no metric-compatible TrueType twin; pick a close bitmap
  or pixel font, or use a font file the title itself ships, and document the choice.
- Convert from the data's codepage to UTF-8 at load.

### Widgets the engine drew itself

Many engines drew their own scroll bars, buttons and list boxes from bitmaps stored in the EXE. Recover the
rules from code and screenshots: scroll-bar geometry and rounding, auto-repeat timing, drag centring,
pressed-state rules (e.g. show the pressed image only while the pointer is over the button; fire on release
over it), list page step, caret width, Shift selection, which keys are handled. Replace standard Windows
dialogs (print, file open) with modern equivalents: save as PNG, SDL file dialog, `SDL_SetClipboardData`.

### Web (Emscripten)

*(Only if the web is a chosen target. General knowledge, not tested in that port; browser behaviour
changes, so verify.)* SDL3 supports Emscripten, so a port built along these guidelines (no shared libraries, own codepage tables, synth
compiled in) mostly just compiles. The work is in the places where a browser is not a desktop:

- **No blocking loops.** The browser owns the main loop; a `while` that waits for an animation, a click or a
  sound freezes the tab. Write the engine as one non-blocking step per frame from the first milestone,
  using SDL3's main callbacks (`SDL_MAIN_USE_CALLBACKS`: `SDL_AppInit`/`SDL_AppIterate`/`SDL_AppEvent`/
  `SDL_AppQuit`), and turn the original's modal waits into states. Emscripten's `ASYNCIFY` can rescue
  blocking code, at a cost in size and speed; treat it as a fallback.
- **The disc image stays on the user's machine.** Never host the image or extracted data on a server. The
  user picks the image (file input or drag and drop); say on the page that nothing is uploaded. Don't
  read it whole into memory: wasm32 memory is limited (and lower on mobile browsers), and copying it into
  Emscripten's in-memory filesystem doubles the cost. Give the VFS a `read_at(offset, length)` back end and
  serve it from the browser: copy the file once into the Origin Private File System and read it
  synchronously from a worker (`createSyncAccessHandle`), or read `Blob.slice` ranges. An extracted folder
  needs a directory picker, which not every browser has, so prefer the image on the web.
- **Persistence:** settings and user data under `SDL_GetPrefPath()` need a persistent backing (IDBFS with
  explicit syncs, or OPFS). Browsers can evict site storage; request persistence and tolerate losing it.
- **Audio needs a user gesture.** Browsers keep audio suspended until the first click or key press, so
  start with a "click to start" screen that is a port addition, not a fake of the original's UI. Expect
  more output latency than on desktop; the audio-master clock (§6) absorbs it if latency is measured, not
  assumed.
- **Background tabs:** frame callbacks stop or slow down when the tab is hidden, while audio may keep
  playing. Decide what the port does (pause media on hide, or let the audio clock carry the picture state
  forward on return) and record it.
- **Avoid threads.** Pthreads need `SharedArrayBuffer`, which needs cross-origin isolation headers
  (COOP/COEP) that many static hosts can't set. A single-threaded design (TinySoundFont has no threads)
  runs anywhere.
- **Display and input:**
  - Scale the canvas for `devicePixelRatio` and keep integer scaling crisp.
  - Fullscreen and clipboard access need a user gesture.
  - Browsers limit custom cursor size, so drawing the cursor into the frame (§6) is the safe choice.
  - The browser keeps some keys (Ctrl+W, F11, and Esc leaving fullscreen), so give port conveniences
    web-safe alternatives.
  - Handle touch if mobile browsers are a target.
- **Bundled files:** the web build has no system fonts or SoundFonts. Ship the ones the port uses, within
  their licences, fetch them separately (cached with the Cache API) rather than preloading them into the
  `.wasm` bundle, and keep the download small (SoundFont size again, §6).
- **"Save as PNG" and similar** become browser downloads; "Quit" has nothing to quit to, so hide it or
  return to the start screen.
- **Testing:** the same screen tests can run in a headless browser (e.g. Playwright) driving the page and
  reading the canvas. A test hook that dumps the indexed framebuffer is more reliable than reading back
  the scaled canvas.

### Drop on purpose

CD drive detection and MSCDEX, version checks, copy protection, the original INI's data path, WinG/DCI/
DirectDraw back ends (use one SDL path), installer/uninstaller, authoring tools, crash dialogs. List them
in the plan as "dropped" so reviewers know it was deliberate.

## 7. Behavioural fidelity: kinds of rules that were hard to find

Each item is an instance of a general kind of rule to look for in your title.

- **Order of operations inside a click.** In one engine, every hotspot of the window received the click
  before the hit test; a hotspot with a "stop media" flag stopped all playing media, and if that stopped
  something the hotspot under the pointer acted only if it also had an "act anyway" flag, otherwise the click
  was swallowed. Look for "stop media, then maybe act" patterns.
- **"Skip" behaviour often lives in the data**, e.g. large hotspots over a film page repeating the finish
  target. Do not hard-code what the data already does.
- **"Nothing happens" is behaviour.** Verify in code, then by trace, that nothing runs: no idle loop, no
  sound on open, sound-only hotspots that change no pixel.
- **Unreferenced assets can still be used by code** (a dial's click sound, a lamp blinking between two EXE
  bitmaps). Cross-check unreferenced files against the EXE's strings.
- **Constants live in the EXE, not the data:** step sizes, timer periods, magic numbers such as `0.9`,
  colours, shadow widths, strip heights. Search the data segment for float and double constants.
- **Tiny pixel facts matter in a regression suite:** a line drawn over a bitmap's first row, corners outside a
  shadow showing the picture beneath. Find them by diffing.
- **Anomalies** (a template id that matches no template name, say): mark "to confirm" and look for a default
  or indirection instead of forcing an interpretation.

## 8. Testing strategy

Layered, cheap to expensive, each runnable from one command:

1. **Format conformance (headless tool):** the VFS's ISO back end vs the directory back end on an extracted
   copy of the CD; pixels and palettes vs a third-party decoder; full canonical dumps, port vs Python
   reference, with `cmp`; frame and audio hashes of every animation, port vs Python; EXE resources
   byte-identical to the Python extraction.
2. **Data-integrity self-test:** resolve every reference, open every page and pop-up through the engine.
3. **Screen tests with the real binary,** headless (Xvfb, or SDL's `offscreen` video driver) with
   `SDL_AUDIO_DRIVER=dummy`: a driver script with start/click/shot/stop, plus a command-line option to jump
   straight to an object or page.
4. **Make runs deterministic.** Give the port a test mode with a virtual clock and a fixed random seed. If
   the original made random choices, reproduce its generator: the Microsoft C runtime `rand()` is
   `seed = seed × 214013 + 2531011; return (seed >> 16) & 0x7FFF`, Borland's uses 22695477 and 1. Find out
   which runtime the EXE was built with and how it seeded.
5. **Regression against the original:** a fixed list of named screens. Each starts from a fresh launch, gets
   through the title by matching screen content, and compares the **client area** with a screenshot of the
   original under Wine. Keep a short list of **masks** for Wine-only differences and for legitimately varying
   content (blinking lamps, font-rendered text). Write a report plus diff images (differences in one colour,
   masks in another). A deliberately wrong shot must fail. Re-run after every milestone. Never commit
   screenshots; they are derived from copyrighted art.
6. **User testing finds bugs traces miss** (e.g. an idle animation swallowing clicks). Go back to the
   original, verify, and record the correction.

## 9. Documentation and process

- Keep three kinds of document: **format specs**, **reverse-engineering notes** with function addresses, and
  a **plan** with a status table and a risks list. Update them in the same commit as the code that changes
  the understanding, and fix stale notes in place; git keeps history.
- Name Ghidra addresses as `segment:offset`, and record the NE segment number next to them: Ghidra's segment
  values depend on how it loaded the file. Note how to recreate the database from the original files.
- Make every command in the docs a copyable fenced line, and make the whole analysis **reproducible from the
  disc image**.
- **Small commits with the reasoning in the message.** The history should read as a lab notebook.
- **Milestones that worked:** (1) skeleton + VFS + bitmap decoder + viewer, (2) all formats in the port's
  language + animation player, (3) engine MVP with one screen or page working end to end, (4) all content,
  (5) widgets, (6) polish (keyboard, cursors,
  settings, packaging), (7) regression harness. Resist building the whole engine before one screen is
  pixel-identical; start the comparison scripts by hand at milestone 3 even if the full harness comes later.
- **Packaging** follows the owner's platform and release choices. What that port used: CPack archives, a
  desktop entry on Linux, MinGW cross-compilation for Windows, a CMake option that builds SDL statically so
  releases run with nothing installed, and CI producing packages on every push. Whatever the choice: never
  package game data. License the new code, check the licences of everything you link or bundle
  (fonts, SoundFonts, ffmpeg), and state clearly that the content belongs to its owners.

## 10. Adapting to a new title

### Win16 vs Win32 targets

| Aspect | Win 3.x (NE, 16-bit) | Win 95 (PE, 32-bit) *(unverified)* |
|---|---|---|
| Executable | NE; use the Ghidra set-up in §4. Some "Win 3.1" titles are Win32s PE programs instead | PE; easier decompiling, flat memory, named imports |
| Graphics | GDI, WinG, DCI, palette manager | GDI, WinG, DirectDraw, DIBSection; 8-bit palettes still common |
| Sound | `waveOut`, MCI (incl. `cdaudio`, `sequencer`), ACM | the same plus DirectSound |
| Video | Video for Windows (AVI: Cinepak, Indeo, Video 1), QuickTime for Windows | the same plus ActiveMovie/MPEG |
| Installer | MS Setup 3.x (SZDD/KWAJ files), early InstallShield | InstallShield (3.x `.Z` archives; 5+ InstallShield `.CAB`/`.HDR`, not Microsoft CAB; `unshield`), Wise, ACME Setup |
| Dynamic analysis | Wine runs most, if it supports Win16; native WinG DLLs from the CD may be needed | Wine is usually better; try `winedbg` and API traces |

### Other engines you may meet *(unverified)*

Director projectors (`.DIR`, `.DXR`, `.CXT`; ScummVM has a Director engine), Authorware, mTropolis,
ToolBook, HyperCard-derived stacks, Visual Basic 3 apps (p-code in the EXE, `VBRUN300.DLL`), Delphi 1 games,
Multimedia Viewer (`.MVB`), MediaView and WinHelp (`.HLP`) based titles. Check for existing open-source
extractors and engine reimplementations first. If the engine runs a bytecode or scripting language (Lingo,
OpenScript, VB p-code), the work changes from "decode data" to "implement a VM".

### Toolbox

This list is for an AI agent doing the work through a shell (and MCP servers where available). Tools
marked † were used in that port; the rest are general recommendations *(unverified in that port)*.

**What makes a tool usable by an AI:**
- It runs non-interactively, from a command line or a script, and exits with a meaningful status.
- It writes text or JSON that can be searched and filtered; GUI-only tools are for the humans on the
  project.
- Its output is deterministic, so two runs can be compared with `diff`/`cmp`.
- Its output can be narrowed (filters, ranges, `jq`, `rg`), because a 2 GB trace does not fit in a
  context window.
- It is wrapped in a script under `tools/` with a time limit (`timeout`), so a hung run fails instead of
  blocking the agent, and so every step is reproducible from the disc image (§9).

**Tools that fit:**

| Task | Tools |
|---|---|
| Disc and archives | `cdrdao read-cd` and `bchunk` (discs with audio tracks), `isoinfo -l` (list ISO 9660/Joliet as text), 7-Zip† (`7z l`/`7z x`), `cabextract`, `msexpand`/libmspack (SZDD, KWAJ), `unshield` (InstallShield 5+) |
| Identifying files | `file`, `binwalk`, `uchardet` (guess a codepage), `xxd`/`hexdump`, `cmp -l` (byte-level differences) |
| Formats | Python† with `struct` writing canonical text dumps (the dumps are what the agent reads and diffs). Kaitai Struct is an alternative: `.ksy` specs are documentation and parser at once, and `ksdump` prints parsed files as JSON/YAML (no plain-C target) |
| Executables | Ghidra† through an MCP bridge† (decompile, xrefs, rename and comment interactively, so the database becomes shared memory between sessions), Ghidra headless (`analyzeHeadless` with scripts) for batch exports; `winedump` (NE/PE headers, imports, exports as text), `wrestool`† (icoutils, resources to files), `strings -e S`, radare2/rizin (`-j` JSON output, `r2pipe`; check its NE support) |
| Running the original | Wine† + Xvfb† + `xdotool`† driven by a script; ImageMagick `import`† for shots. QEMU is the most scriptable emulator for a second oracle: its monitor/QMP can take a `screendump`, `sendkey` and move the mouse, returning JSON. GUI emulators (86Box, PCem) are for humans |
| Traces | `WINEDEBUG` channels written to a file, then filtered with `rg`/`awk`, never read whole. Limit `+relay` with the `RelayInclude`/`RelayExclude` registry values to the APIs of interest. `winedbg --gdb` or plain `winedbg` for scripted breakpoints |
| Pixels | ImageMagick `compare -metric AE` (a number, plus a diff image), Pillow† + NumPy (masks, crops, reports), OpenCV `matchTemplate` (find a decoded bitmap in a screenshot and print its offset) |
| Media | `ffprobe -of json`, `sox --i` and `sox … stat`, `mido`/`midicsv` (MIDI as text events), sample and frame hashes from the reference reader |
| Port hardening | ASan/UBSan on every test run; libFuzzer or AFL++ on each format reader, with the disc's real files as the seed corpus; `clang-tidy` |

**Seeing and hearing:**
- An AI can look at screenshots, but cannot count pixels by eye. Decide with numbers (difference
  counts, offsets, hashes) and look at a cropped diff image only to understand a failure.
- To reason about exact pixels, dump a small region of the indexed framebuffer as a grid of palette
  indices.
- It cannot hear. Check audio through traces (`waveOut` calls, file opens), sample hashes against the
  reference reader, MIDI event dumps, and if needed a `sox … spectrogram` image.

**Tools to build for the agent.** Plan these from the first milestone; they pay back in every later
session:
- A port CLI that dumps any format, resource or object as text/JSON.
- A `--goto <page|object>` option, and an input script (click x y, key, wait-for-screen, shot).
- A command that dumps engine state (current page, pop-up stack, playing media, timers) as JSON.
- A deterministic mode (§8).
- One `tools/check` command that runs every test layer and prints a short summary with a non-zero exit
  code on failure.
- A text export of the decompilation (functions, strings, xrefs) that `rg` can search, kept out of the
  repository like the Ghidra database.
- A `CLAUDE.md` (or equivalent) pointing to this file, the specs, the notes and these commands.

### First-hour checklist for a new disc

1. Make the image (BIN/CUE if the disc has audio tracks), extract it, run a manifest script.
2. Classify files by extension and magic bytes. Set redistributables aside.
3. Find the main EXE and the one big non-media data file. Read the import table, the resources and the
   strings.
4. Search for an existing reimplementation or extractor for the engine.
5. Decide: generic engine plus data file (follow §3–§6), or bytecode engine (look for existing tools first).
6. Set up Wine headless, see if the title runs, take a screenshot and a short recording.
7. Write the inventory document and the plan with milestones **before** coding.

### Questions that decide the architecture

- Is there one global palette? Indexed framebuffer or RGBA?
- Is text rendered at runtime, and in which font? Do you need text layout?
- Is media in standard formats or a custom container? How is audio interleaved? Is there CD audio or MIDI?
- Is there scripting (expression evaluator, event/action tables, a VM)?
- Which timing source did the original use (`WM_TIMER`, `GetTickCount`, `timeGetTime`, MCI notify, `waveOut`
  callbacks), and at what effective resolution? That is the clock you must replace.
- What does the program paint itself beyond bitmaps (title bars, shadows, controls, cursors)?
- Does it make random choices or keep user state (bookmarks, scores)?
- Which features exist in code but are unused by the data (transitions, transparency, tours)? Prove they are
  unused, then leave them out.

## 11. Common pitfalls

- Treating decompiler output as truth when arguments are missing or segments are mis-fixed.
- Believing a Wine-only artefact is original behaviour (frame skipping, white shadow squares, frame sizes).
- Forgetting that the visible area may be smaller than the nominal resolution.
- Deciding the platforms, fidelity bar or stack yourself instead of asking the project owner.
- Using a library BMP loader for RLE8 or palette-indexed data and losing the indexed palette.
- Mixing up number spaces: 1-based string indices, 0-based object-table indices, element ids.
- Assuming little-endian everywhere (a data file can be big-endian while a media file is little-endian).
- Using the video clock as master, or reproducing frame skipping.
- Copying nominal timer values without accounting for the 55 ms tick of Windows 3.x.
- Imaging a mixed-mode disc as `.iso` and losing its audio tracks.
- Shipping MIDI pre-rendered to OGG (a derivative of the content) instead of embedding a small synth, or
  bundling a SoundFont or OPL bank whose licence or origin is unclear.
- Treating cursors as an OS detail: missing the per-hotspot hand, losing inverted (AND=1/XOR=1) pixels in
  a colour `SDL_Cursor`, or leaving a 32×32 cursor unscaled at 3×.
- Copying the original's blocking waits (modal loops, "wait until the animation ends") into the port; it
  rules out a web build later.
- Hard-coding behaviour that the data already expresses (skip hotspots, navigation targets).
- Committing derived screenshots, extracted assets or reverse-engineering databases.
- Adding features before every original screen is verified.
