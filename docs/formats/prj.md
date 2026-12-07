# PRJ — project file (`DATA/START.PRJ`)

Opened at start-up as `<data dir>Start.prj`; if it opens, the program runs as the player
**[code 0x405ee0]**. Load: `OpenProject` **[code 0x408520]** → `FUN_004060e0` **[code]**. Readers:
`tools/prj.py`, `src/formats/grp.c` (`prj_parse`); dumps identical. Conventions as in [bdf.md](bdf.md).

| Field | Type | Value on the disc | Notes |
|---|---|---|---|
| version | u32 | 1 | 0 = no product key |
| first page | CString | `page1.bdf` | doc+0x1f0; opened after the project **[code 0x408520]** |
| close page | CString | `close.bdf` | doc+0x1f4 — loaded once when the program closes, in player mode: `OnCloseDocument` **[code 0x4091e0]** (engine.md §Closing) |
| u_bc20 | u32 | 11 | stored in the object at doc+0xbc, +0x20 |
| pages | u32 n + n × CString | 108 names | editor list, **stale**: 50 listed pages do not exist, 193 existing pages are not listed **[data]** |
| groups | u32 n + n × CString | 10 names | editor list, includes `START.PRJ` twice and 2 missing groups **[data]** |
| product key | CString | each byte + 0x21 | must decode to `Matematyka`, else the program posts `WM_CLOSE` **[code 0x4060e0]** — third copy-protection check, dropped |
| project script | u32 1 + CString | 12 398 bytes | object at doc+0xa0, same class as the page script: global variables (`userName`, `totalScore`, `saveTasks[200]`, …) |

The page and group lists are not used by the player for navigation: pages are reached by
`LoadPage(...)` calls in scripts (literal names or `Format("14_1_1_%d.bdf", n)` patterns), groups by
`LoadGroup(...)`.

## Reference cross-check **[data, `tools` one-off, see RE_NOTES]**

Every page and group named by a script (literal or expanded `%d` pattern) or by a VideoHolder exists.
Files not reached by scripts: `PAGE1.BDF` and `CLOSE.BDF` (named by the project), `PAGE7A.BDF` (CD
check copy), `GRDZIEN.GRP` (unused). One `LoadPage("14_a_5_1.bdf")` names a missing page, but it is
inside a comment.
