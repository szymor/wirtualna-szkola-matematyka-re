# The page script language

Every page (BDF) carries its script as source text; `START.PRJ` carries the project script (global
variables). The engine interprets the **source text directly** — there is no bytecode and no syntax
tree: a cursor walks the text, and a "precompiler" only records offsets (handlers, switch tables,
user functions). The port reproduces this model: precompiler tables from the same rules, and an
interpreter that walks the text with the same rules, including the quirks below.

Evidence labels as in [PORTING_PLAN.md](PORTING_PLAN.md); addresses are in `WSMatem.exe`.
Corpus: 250 page scripts + the project script, 4.8 MB, 210 381 lines (`work/scripts/`, extracted by
the readers; not committed).

Status (M3, 2026-11-30): lexical rules, precompiler, expression evaluation and control flow are
traced; the precompiler is reimplemented in Python and C and reproduces the tables stored in all 250
pages. Not yet traced: declarations and variable scopes, assignments and `++`/`--`, the operand
parser (literals, variables, arrays, calls), built-ins, methods of `CString`/`CRect`/`CVarStorage`,
component calls, type conversions, runtime error handling — see the end of this document.

## 1. Lexical rules **[code 0x417380, 0x4107e0]**

- Source bytes are CP1250. Line ends CRLF (only `\n` matters).
- Whitespace: space, tab, `\n`, `\r`.
- Comments: `/* … */` and `// …` (up to, not including, `\n`). An unterminated comment, or a `//`
  comment in the last line without a newline, is an error ("Unexpected end of file found. Comment
  error"). Strings are **not** special for comment skipping. After one comment the token reader checks
  for whitespace before looking for another comment, so `/*a*//*b*/` is read as a comment followed by
  tokens.
- **Word characters**: `0-9 A-Z a-z _ "` and the CP1250 Polish letters ą Ą ę Ę ó Ó ś Ś ł Ł ż Ż ź Ź ć Ć
  ń Ń (0xB9 0xA5 0xEA 0xCA 0xF3 0xD3 0x9C 0x8C 0xB3 0xA3 0xBF 0xAF 0x9F 0x8F 0xE6 0xC6 0xF1 0xD1).
  Note `"` is a word character: a string literal without spaces is one word token.
- **Operator characters**: `* / + - = & | ! ~ ^ < >`. The general token reader takes a run of these and
  stops after the first `=` (`<=` and `==` are one token, `=-` is `=` then `-`).
- Anything else is a one-byte token: `( ) [ ] { } , ; : .` etc.
- The token reader [code 0x417380] skips whitespace and comments, leaves the cursor at the token start,
  returns the token length and the byte **after** a word/operator token (or the byte itself for a
  one-byte token). Callers branch on that byte, e.g. a word followed by `(` is a call.

Keywords (table at 0x439528, same order in the precompiler's copy): `break` 0, `continue` 1, `else` 2,
`switch` 3, `case` 4, `default` 5, `if` 6, `return` 7, `while` 8. There is no `for`, `do`, `goto`.

Types (index = type code used everywhere): `char` 0, `int` 1, `long` 2, `float` 3, `unsigned` 4,
`UINT` 5, `BYTE` 6, `BOOL` 7, `void` 8, `CString` 9, `CRect` 10, `CVarStorage` 11.

## 2. Program structure

A script is a sequence of function definitions `type name(params) { … }` and handler definitions:

- **Page events** (11, table at 0x43a408): `OnTimer()`, `OnKeyDown(UINT x)`, `OnKeyUp(UINT x)`,
  `OnLButtonDown(int x, int y)`, `OnLButtonUp(int, int)`, `OnRButtonDown(int, int)`,
  `OnRButtonUp(int, int)`, `OnClosePage(void)`, `OnOpenPage()`, `OnMouseMoveStart()`,
  `OnMouseMoveStop()`. `OnOpenPage` and `OnClosePage` are mandatory. Variables declared in
  `OnOpenPage` are global for the page (comment in every script; to be confirmed in M3 part 2).
- **Component events**: `void Component.Event(args) { … }` where `Component` is a component's script
  name on this page (e.g. `Video_Holder.TheEnd`), or `Group.Component.Event` for a component of a
  loaded group. Event names come from the component's stored descriptor (see formats/bdf.md).
- **User functions**: `type name(params) { … }`.

Uses on the disc (`tools/script_inventory.py`): page events OnOpenPage/OnClosePage 250, OnTimer 243,
OnKeyDown 169, OnKeyUp 73, mouse 66; component event handlers 1 668 on pages and 3 002 on groups;
4 003 user-function calls.

## 3. Precompiler **[code 0x425fd0]**

Runs when a page is opened (`OpenPage` 0x4078b0), when a page is loaded in the editor, and after
`LoadGroup` (0x412750, to bind `Group.*` handlers). Four passes over the whole text; all offsets are
byte offsets into the script. The editor stores the results in the page (component event `e0` fields
and the "store", formats/bdf.md), but the player recomputes them; the stored copy lacks `OnKeyUp`.

The passes scan byte by byte with an inline tokenizer that differs from the general one: after a
word or operator run (the operator run does **not** stop at `=`) it skips only spaces and tabs to find
the "next char"; whitespace gives length 0; any other byte length 1. After each token the scan moves
by token length + 1 (the byte after the token is never inspected as a token start).

1. **Event binding** [code 0x4266b0]. All component event offsets are reset. For every word followed
   by `.`: if the word is a prefix of `Group.` (e.g. `Group`), the token is extended over the dot and
   the next word and matched against group components; otherwise, if the word equals a page
   component's name, the word after the dot (length from the inline word/operator rule, 0 if
   whitespace) is matched against that component's event names, and the offset just after the event
   name is recorded. The **last** occurrence in the text wins; strings are not skipped (comments are).
2. **Switch tables** [code 0x426150]. For each `switch` followed by `(` while no switch is open: find
   the matching `)` by raw parenthesis counting, expect `{` (offset recorded as the table key), then
   at brace depth 1 record `case <value>:` (value evaluated by the expression evaluator; all 17 893
   labels on the disc are integer literals, 18 are `-1`) with the offset of the first token after the
   colon, and `default:` likewise. At the closing brace the end offset is the first token after `}`;
   scanning then **restarts just after the switch's `{`** (plus the length of the token found at the
   end position), which is how nested switches are found later. At most 100 switches.
3. **Page handlers** [code 0x427130]. For each page-event name followed by `(`: one definition each
   ("Too many X() functions"); `OnKeyDown/OnKeyUp` must have a parameter starting with `UINT`,
   `OnClosePage` with `void`, mouse-button handlers two parameters starting with `int`. The recorded
   offset is the `(` (for `OnOpenPage`: the first token inside its body). A handler whose body is
   empty (`{` followed by `}`) is recorded as 0 (absent).
4. **User functions** [code 0x427a80]. For each type name followed by a word and `(` where the word is
   neither a built-in nor a page event: record (offset of the name, type index). At most 100.

**[data]** `tools/script_pre.py` and `src/script/precompile.c` reproduce, for all 250 pages, every
stored component event offset, every switch table, every stored handler offset and the user-function
tables (`tools/check.sh` steps 3b and 5).

## 4. Expressions **[code 0x41b2b0]**

An expression ends at the first `, : ; { }` (at any nesting depth) or at a `)`/`]` that closes more
than was opened. Evaluation is **strictly left to right with no precedence**:

- An accumulator holds the value so far. Each binary operator is applied as soon as its right operand
  has been read: `a + b * c` is `(a + b) * c`; `x == 1 + 1` is `(x == 1) + 1`.
- Operators: `* / + -`, comparisons `<= < >= > == !=` (result in the accumulator), `&&`, `||`.
- `&&`: if the accumulator is 0 the whole expression ends with that value (0); otherwise it is dropped
  and evaluation continues with a fresh operand. `||`: if the accumulator is non-zero the whole
  expression ends with that value; otherwise it continues fresh. So `A && B || C` behaves like
  `A && (B || C)` and `A || B && C` like `A || (B && C)`.
- `(` starts a nested expression; `[` indexes arrays. A `-` with no accumulator or right after an
  operator belongs to the operand (negative literal / negation, details in M3 part 2).
- `!` alone (not `!=`) is an error ("Unknown argument"). A single `&` passes a variable by reference
  ("Unknown argument '&'" if the name is not a variable).
- **Arithmetic type = the left operand's type**: `char + int` yields a `char` (byte arithmetic),
  `int / unsigned` divides signed, `unsigned / x` unsigned, float with integer converts the integer;
  float results stored into integer accumulators go through `ftol` (truncation). Full matrix in the
  code (types 0–7); `CString`/`CRect`/storage operands give "Arguments type mismatch".

## 5. Statements **[code 0x417560]**

A block is executed statement by statement until `}` (or, for a single-statement body, one
statement). The statement kind is chosen from the byte after the first token:

| Byte after first token | Statement |
|---|---|
| `(` | built-in call [0x411500]; keyword statement (`break`, `continue`, `switch`, `case`/`default` label, `if`, `return`, `while`); user-function call [0x410260] |
| `.` | component call `Component.Method(…)` / `Group.Component.Method(…)` [0x419910]; or a variable's member (`CString`/`CRect`/`CVarStorage` method or `CRect` field) [0x4137c0] |
| `}` | end of block |
| other | tried in order: [0x418070], [0x4132a0], [0x418770], [0x41a510] — declarations, assignments, `++`/`--` (M3 part 2) |

Simple statements must end with `;` ("Syntax error : missing ';'"). Result codes: 1 statement done,
2 control statement done (no `;`), −11 `break`, −10 `continue`, −12 `return`, 0 error.

- **`if (cond) stmt-or-block [else stmt-or-block]`** [code 0x4190d0]. After the condition the byte at
  the cursor is skipped **without checking that it is `)`**. Condition false ⇔ the accumulator's 32
  bits are 0. A skipped branch is skipped by raw brace counting (`{…}`, comments skipped, strings not)
  or up to the next `;`. `else` is recognised by a **prefix** comparison of the next token.
- **`while (cond) body`** [code 0x418b60]. `)` is required. Block body: runs with the "in loop" counter
  raised and the "in switch" counter cleared; `break` leaves the loop, `continue` re-evaluates the
  condition, `return` propagates; if the stop flag (set e.g. by `LoadPage`) is set after the body, the
  loop ends. **Single-statement body: result codes are ignored** (the loop tests the wrong variable),
  so `break`/`return` in an unbraced loop body do not leave the loop.
- **`switch (expr) { … }`** [code 0x4182d0]. Finds the precompiled table whose key equals the offset
  of the `{`; compares the 32-bit accumulator with each case value; jumps to the matching case or
  `default`, executes until `break` or the closing `}`, and continues at the table's end offset.
  Without a match and without `default`, execution continues at the end offset. `continue` is
  disabled inside the switch body; the "in switch" counter is incremented but not decremented here
  (to be checked with the handler entry code). A `case`/`default` label met while executing (fall
  through) is skipped up to its `:`.
- **`return [expr];`**: evaluates the optional expression (parenthesised or not) into the function
  result.
- `break` outside a loop/switch: "Illegal break"; `continue` outside a loop: "Illegal continue".

## 6. Calls

Built-ins (18, table at 0x43a438; calls on the disc): `SetCursor` 5 007, `Random` 1 452, `LoadPage`
962, `FadeScreen` 767, `SetTimer` 364, `EnableScreen` 340, `DisableScreen` 338, `CloseGroup` 281,
`LoadGroup` 239, `IsProject` 232, `Debug` 17, `ShowBuffer` 8, `CreateDirectSound` 7,
`ReleaseDirectSound` 3, `Exit` 2, `PrintBuffer` 1, `MessageBox` 0, `SetDisplayMode` 0.

Variable methods: `CString` — `Format` 1 031, `GetString` 498, `GetLength` 347, `Compare` 97,
`SetBufferLength` 56, `ReleaseBuffer` 56, `SetString` 33, `Empty` 6, `CompareNoCase` 1; `CRect` —
`SetRect` 640, `IntersectRect` 16, `PtInRect` 7, fields `left` 3 264, `top` 3 141, `right` 1 710,
`bottom` 1 237 (`Width`, `Height`, `InflateRect`, `OffsetRect`, `UnionRect` unused); `CVarStorage` —
`SaveVar` 13, `LoadVar` 8, `OpenSection` 7, `CloseSection` 6, `OpenStorage` 5, `CloseStorage` 5,
`DeleteSection` 1 (persistent user data).

Component methods: 60+ names (e.g. page: `PlayDSound` 1 785, `Stop` 801, `ChangePhase` 503,
`SetText` 499; groups: `Play` 4 205, `ChangePhase` 2 356, `MoveTo` 2 016) — full list from
`tools/script_inventory.py`. They are called through `IDispatch` with the argument types from the
stored method table (formats/bdf.md).

**Static check [data]**: every component call and handler on the disc resolves against the stored
descriptors, except two faults in the original data — `PAGE15E1` calls `Sound.PlayDSound(textID)`
but has no component named `Sound` (it has `Sound_Holder`), and `PAGE5B` defines
`HotSpot_Holder.LeftButtonClickUp`, not an event of that component (so it never runs).

## 7. Not yet traced (M3 part 2)

- Statement handlers 0x418070, 0x4132a0, 0x418770, 0x41a510 (declarations, assignment operators
  `= += -= *=`, `++`/`--`), variable storage (`this+0x78` stack, count at `+0x1018`), scopes (page
  globals from `OnOpenPage`, project globals, locals, redeclaration "Variable name redefinition").
- Operand parser 0x41c720 (numeric and string literals, arrays, calls inside expressions, unary
  minus), the comparison helpers 0x41ecd0…0x420e00 and conversion rules.
- Built-ins 0x411500, user calls 0x410260 (argument passing, `&` references, return values),
  component calls 0x419910 (`IDispatch::Invoke`, argument conversion), variable methods 0x4137c0,
  CString `Format` (printf subset).
- Runtime errors: what the player does on "Unrecognize command" etc. (the editor shows the debug
  window; the player's behaviour decides what happens on `PAGE15E1`).
- Handler entry/exit: reset of the in-switch/in-loop counters, the stop flag, timers.
