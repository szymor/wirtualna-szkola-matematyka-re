# The page script language

Every page (BDF) carries its script as source text; `START.PRJ` carries the project script (global
variables). The engine interprets the **source text directly** — there is no bytecode and no syntax
tree: a cursor walks the text, and a "precompiler" only records offsets (handlers, switch tables,
user functions). The port reproduces this model: precompiler tables from the same rules, and an
interpreter that walks the text with the same rules, including the quirks below.

Evidence labels as in [PORTING_PLAN.md](PORTING_PLAN.md); addresses are in `WSMatem.exe`.
Corpus: 250 page scripts + the project script, 4.8 MB, 210 381 lines (`work/scripts/`, extracted by
the readers; not committed).

Status (M3, 2026-11-30): the language is traced (lexing, precompiler, expressions, statements,
declarations and scopes, assignments, operands, user/built-in/component calls, variable methods,
conversions, runtime errors). The precompiler is reimplemented in Python and C and reproduces the
tables stored in all 250 pages; the interpreter is reimplemented in C (`src/script/interp.c`), covered
by unit tests (`tests/interp_test.c`) and a dry run of every handler on the disc (§7). What is still
open is listed in §8.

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

## 5a. Variables **[code 0x4168d0, 0x418070, 0x4132a0]**

- One stack of variable records (max 1 000, "Too many variables"): name, type code, element count
  (0 = scalar), value. Numeric types (0–7) keep their value in 4 bytes (a `char`/`BYTE` only in the
  low byte); `CString`, `CRect` (4 × int: left, top, right, bottom) and `CVarStorage` hold objects.
- **Declaration** `type name;` or `type name[expr];` (one name per statement; arrays are zeroed /
  empty, size = the expression's value, must be non-zero). `void` as a statement start is skipped.
  Globals are the first N records (count at +0x74); a new name is checked **only against the
  globals**, and with a prefix comparison (`strncmp(global, name, len(name))`): declaring `ab` while a
  global `abc` exists fails with "Variable name redefinition (global)". Locals are never checked, so
  a handler may declare the same local twice; lookups go newest first, so the newest one wins.
- `type name = expr;` is a declaration followed by an assignment statement starting at the `=`
  (see 5b); 5 000+ declarations on the disc use an initialiser.
- Lookup everywhere is by exact name, newest record first.

## 5b. Assignment operators **[code 0x41a510 → 0x41d510]**

Operators (table at 0x439670): `*=` 0, `/=` 1, `+=` 2, `-=` 3, `=` 4, `++` 5, `--` 6 (statement
form only; `x++` / `x--` — there is no prefix form and no use inside expressions).

- The **target is found by scanning backwards** from the operator: skip whitespace, then back to the
  previous whitespace or `;`. The text found there is read as `name`, `name[index]`, `rect.field` or
  `rects[index].field` (CRect fields `left top right bottom`). So `a[ i ] = 1` (spaces inside the
  brackets) does not find its target; the disc never writes it that way **[to check with the corpus]**.
- The right side is evaluated with the target's type as the context type (so literals are read in the
  target's type), then combined in the **target's type**: `char`/`BYTE` in 8 bits, integers in 32 bits,
  `float` in single precision; a float stored into an integer goes through `ftol` (truncation).
- `++`/`--` add ±1 in the target's type (±1.0 for float).
- Quirk: `/=` falls through into the `+=` code (`x /= y` computes `x / y + y`); no script uses `/=`.
- Errors: "Cannot find left argument", "Bad right argument", "Variable conversion error",
  "Array size access error" (index ≥ size; negative indices are not checked — see §7 for the
  port).

## 5c. Operands **[code 0x41c720]**

An operand is, in this order:
1. a **variable** (newest first, exact name): its value with its type; `name[expr]` (the index
   evaluated with the element type as context; only `index >= size` is checked); `CString`/`CRect`/
   `CVarStorage` variables go to their member/method handler [0x4137c0] and yield its result;
2. a **string literal** `"…"` [0x412df0] → a `CString` value;
3. a **numeric literal**: decimal (`atoi`/`atol`/`atof`), `-` followed by a number, or `0x…` hex —
   **converted to the context type** (the accumulator's / target's type; 1 = `int` at the start of an
   expression): `char` keeps the low byte (sign-extended), `BYTE`/`BOOL` `& 0xFF`, `float` via `atof`
   (the fraction digits after `.` are skipped by hand). So in `c + 300` with `char c`, 300 is read as
   44. A leading `-` always means a literal: `-a` is `atoi("-a")` = 0, not the negated variable
   (the disc never writes it; `a -` with a trailing `-` does negate, §4);
4. otherwise a **built-in call** [0x411500] or **user-function call** [0x410260]; its return value is
   the operand ("Argument value error" if it returns nothing, "Unknown Argument type" if it is none of
   these).

## 5d. Functions, handlers and scopes **[code 0x410260, 0x4161a0, 0x4161f0, 0x427e70, 0x41a550, 0x410890]**

- **Project globals** [0x427e70]: when the project is loaded, all variables are freed and the project
  script (`START.PRJ`) is executed once from its start as a statement block. Everything it declares
  becomes a global (global count +0x74 = variable count afterwards) and lives for the whole session.
- **Page open** [0x41a550]: all variables above the globals are freed (the previous page's
  variables), the page timer is killed, the return value is cleared, the stop flag and the in-switch
  counter are reset, and the statements of the `OnOpenPage` body (offset from the precompiler) are
  executed **without a call frame** — variables declared there stay until the next page opens ("global
  for this page").
- **Calls** (user functions and all other handlers) [0x4161a0 → 0x4161f0]: if the stop flag is set
  (e.g. after `LoadPage`), the call does nothing and succeeds. Otherwise each parameter `type name` is
  declared as a new local and assigned its argument converted to the parameter type (`void` parameters
  are skipped; the argument count must equal the parameter count — "Function parameters error"); the
  body runs with the in-switch/in-loop counters cleared; afterwards **every variable created during
  the call is freed** (scope = call frame, not block). Arguments are evaluated before the call with
  `int` as the context type, separated by `,`, at most 100.
- **User-function lookup** [0x410260]: the table is searched in order with
  `strncmp(called name, function name, length of the called name)` — a **prefix match**: calling `Get`
  finds a function `GetValue` if it comes first.
- **Return value**: a `void` function must not return a value and a typed one must; object types must
  match ("Return argument error").
- **OnTimer** [0x410890]: runs only if defined, not already running (re-entry guard +0x14e0) and the
  page is loaded; through the call path above. Other page events: wrappers 0x410930…0x411300;
  component events: 0x42a850 (to be traced for their arguments).
- **Runtime errors**: the error text plus " in line:N" (or " in Event or User Function. Line:%d") is
  shown — in the editor with the script window; **in the player as a message box "Script code error",
  after which the program posts `WM_CLOSE` and quits**. So a script fault on a path a player reaches
  ends the game (relevant to `PAGE15E1`, §6).

## 6. Calls

Built-ins (18, table at 0x43a438; calls on the disc): `SetCursor` 5 007, `Random` 1 452, `LoadPage`
962, `FadeScreen` 767, `SetTimer` 364, `EnableScreen` 340, `DisableScreen` 338, `CloseGroup` 281,
`LoadGroup` 239, `IsProject` 232, `Debug` 17, `ShowBuffer` 8, `CreateDirectSound` 7,
`ReleaseDirectSound` 3, `Exit` 2, `PrintBuffer` 1, `MessageBox` 0, `SetDisplayMode` 0.

**Built-in behaviour [code 0x411500]** (built-ins are only recognised while a page is loaded,
doc+0xe0; otherwise the name falls through to user functions). Arguments are expressions with `int`
context and must be of type `int` unless noted ("Function argument error").

| Built-in | Arguments | Effect |
|---|---|---|
| `MessageBox` | `"text"` | stores the text the first time only (doc+0xcc flag); shows nothing here |
| `Random` | `(a, b)` | `a + r` where `r = rand() % (|b − a| + 1)` (0 if `b == a`), negated if `b < a`; MSVCRT `rand()` |
| `FadeScreen` | 2 or 3 ints | palette fade (view 0x40eaf0, M4) |
| `LoadPage` | `"name.bdf"` (CString context) | runs `OnClosePage` first (0x410960; if that fails, stop), stores the next page name (doc+0xc0), sets the stop flag, notifies every page component (vtable +0x40), marks the page change (doc+200) and ends the handler |
| `Exit` | – | sets the stop flag and posts `WM_CLOSE` |
| `SetTimer` | ms | page timer (view 0x40eb30) |
| `SetCursor` | index | cursor (view 0x40eba0) |
| `CreateDirectSound` / `ReleaseDirectSound` | – | open/close the sound device (0x404fe0 / 0x4050e0) |
| `EnableScreen` / `DisableScreen` | – | frame flag +0x70 = 1 / 0 |
| `ShowBuffer` | – | present the frame (0x40e1f0) |
| `IsProject` | – | returns 1 if a project is loaded, else 0 |
| `Debug` / `LoadGroup` / `SetDisplayMode` / `PrintBuffer` | | 0x4124d0 / 0x412750 / 0x411ee0 / 0x4121e0 (to trace) |
| `CloseGroup` | – | doc+0xd0 = 1 (group closed at the end of the handler, to trace) |

**Component calls [code 0x419910]**: `Component.Method(args)` (page component, or `Group.Component`).
The component name is matched **exactly** (same length, then `strncmp`) [code 0x417560 '.' branch]:
page components by the token before the `.`; for `Group.` the token is extended to the next `.`, and
the whole `Group.Name` is compared — group components are stored under that full name in the `.GRP`
[data]. A name matching no component falls through to variable members and then to the assignment
table, so an unknown component is "Unrecognize command". The method is looked up in the component's stored method table with `strncmp(method name, token,
token length)` (prefix match); arguments are evaluated according to the method's argument type codes
(`VARTYPE`): integer kinds (VT_I2/I4/BOOL/I1/UI1/UI2/UI4/INT/UINT, also 6) with `int` context —
accepted if the value is `char/int/long/unsigned/UINT/BYTE` (not `float`, not `BOOL`); VT_R4 with
`float` context and must be `float`; string/pointer kinds (VT_BSTR 8, VT_PTR 0x1a, 0x42–0x5a) with
`CString` context — a `CString` or a `&variable` reference. The count must match ("Function does not
take %d parameters"); then `IDispatch::Invoke` with the method's dispatch id. Component calls are
**statements only** (not operands); methods that answer something write into `&` reference
arguments (e.g. `GetPosition`, `PointInHotSpot`, `GetText`).

**String literals [code 0x412df0]**: the raw bytes between `"…"` (CP1250), no escape sequences; the
scan stops at `;` even inside the quotes, so a literal cannot contain `;`.

Variable methods: `CString` — `Format` 1 031, `GetString` 498, `GetLength` 347, `Compare` 97,
`SetBufferLength` 56, `ReleaseBuffer` 56, `SetString` 33, `Empty` 6, `CompareNoCase` 1; `CRect` —
`SetRect` 640, `IntersectRect` 16, `PtInRect` 7, fields `left` 3 264, `top` 3 141, `right` 1 710,
`bottom` 1 237 (`Width`, `Height`, `InflateRect`, `OffsetRect`, `UnionRect` unused); `CVarStorage` —
`SaveVar` 13, `LoadVar` 8, `OpenSection` 7, `CloseSection` 6, `OpenStorage` 5, `CloseStorage` 5,
`DeleteSection` 1 (persistent user data).

**Variable methods [code 0x4137c0]**: `var[.method(args)]` or `var[index].method(args)`; without a
method a `CString`/`CRect` variable yields a copy of its value.

- `CString` [0x414950]: `GetLength()` → int; `Empty()`; `Compare(s)` / `CompareNoCase(s)` → int
  from `_mbscmp` / `_mbsicmp` (`s` is a string literal or an expression yielding a CString);
  `Format("fmt", args…)` (up to 100 arguments; floats are passed as doubles, CStrings as their text,
  everything else as a 32-bit int; the corpus uses only `%d` 1 163, `%s` 266, `%c` 25, `%02d` 3);
  `SetString("…")`; `GetString()` → copy; `SetBufferLength(n)` (`GetBufferSetLength`) and
  `ReleaseBuffer()` (`ReleaseBuffer(-1)`), used together to truncate to `n` characters **[the
  original exposes uninitialised bytes if n > length; the port truncates only]**.
- `CRect` [0x415010] (Win32 semantics): `Width()`, `Height()`, `PtInRect(x, y)` (left/top
  inclusive, right/bottom exclusive), `SetRect(l, t, r, b)`, `InflateRect(dx, dy)`,
  `OffsetRect(dx, dy)`, `IntersectRect(a, b)` / `UnionRect(a, b)` (set this rectangle, return 1/0;
  an empty intersection becomes 0,0,0,0), fields `left top right bottom` (read here, written by
  assignment, §5b). Integer arguments must be of type `int` exactly ("Function argument error"
  otherwise, e.g. for a `char` variable).
- `CVarStorage` [0x414010] (persistent user data, backend class 0x42bf10…0x42c9f0, file format
  to trace in M5): `OpenStorage(name)` → 1/0, `CloseStorage()`, `EmptyStorage()`,
  `OpenSection(name)`, `CloseSection()`, `DeleteSection(name)`, `SaveVar(variable)`,
  `LoadVar(variable)` (the argument is a variable name, looked up newest first).

**Conversions on `=` [code 0x41e8f0]** (target ← value): `char`/`BYTE` ← low byte (float via `ftol`);
`int`/`long`/`unsigned`/`UINT` ← `char` sign-extended, `BYTE`/`BOOL` zero-extended, float via `ftol`
(truncation); `float` ← converted value. **Assigning to a `BOOL` or to an object variable with `=` is a
"Variable conversion error"** (no script does it).

**Comparisons [code 0x41ecd0…0x420e00]**: computed numerically between the two values; the result is
1 or 0 **in the left operand's type** (1.0/0.0 for a float). Comparing `CString`s with `==` is
"Arguments type mismatch" (scripts use `Compare`).

Component methods: 60+ names (e.g. page: `PlayDSound` 1 785, `Stop` 801, `ChangePhase` 503,
`SetText` 499; groups: `Play` 4 205, `ChangePhase` 2 356, `MoveTo` 2 016) — full list from
`tools/script_inventory.py`. They are called through `IDispatch` with the argument types from the
stored method table (formats/bdf.md).

**Static check [data]**: every component call and handler on the disc resolves against the stored
descriptors, except two faults in the original data — `PAGE15E1` calls `Sound.PlayDSound(textID)`
but has no component named `Sound` (it has `Sound_Holder`), and `PAGE5B` defines
`HotSpot_Holder.LeftButtonClickUp`, not an event of that component (so it never runs).

## 7. Port: interpreter, deviations and dry run

`src/script/interp.c` walks the text with the rules above, one function per original routine
(addresses in the comments). The engine plugs in through `ScriptHost` (built-ins after argument
evaluation, component calls with evaluated arguments and writable `&` references, `rand`,
`CVarStorage`, `OnClosePage` for `LoadPage`).

**Deviations** (all on paths where the original has undefined behaviour or crashes; none is reached by
the dry run except as noted):
- integer division by zero: error "Integer division by zero" (the original raises a CPU exception);
- negative array index: error "Array error (negative index)" in operands, member access and
  assignment targets (the original reads before the element table, or uses the table itself as the
  object, and corrupts memory on writes);
- `SetBufferLength(n)` only truncates (the original exposes uninitialised bytes if `n` > length);
- only the first error of a handler is kept (nested failures in the original overwrite the message
  with the same "Script code error" exit anyway); the line number is that of the failing statement;
- `CompareNoCase` folds ASCII only (`_mbsicmp` under the C locale does the same for CP1250 bytes
  ≥ 0x80 — to confirm in M5 with the Wine oracle);
- tools may set a statement budget (`interp_set_step_limit`); the player does not.

**Dry run** (`wsm-tool scriptrun DISC [PAGE]`, stub engine: every component call succeeds, `&`
answers 0, `IsProject` 1, `LoadGroup` loads the group's components): for each page, globals from
`START.PRJ`, then `OnOpenPage`, then every other page handler and every bound component event, each
on a freshly opened page with all arguments 0; a failing handler is retried with arguments 3 and 10,
then "warm" (after every other handler of the page has run once). Result on the disc:

| | |
|---|---|
| pages / handlers run | 250 / 2 371 |
| pass with arguments 0 on a fresh page | 2 328 |
| pass only with other arguments or after other events | 11 |
| need game state the stub cannot produce (negative index, e.g. `dzialania[biezaceDzialanie]` while `biezaceDzialanie` is still −1) | 31 |
| fail | 1 — `PAGE15E1` `Text_Holder.ClickOnText`: `Sound.PlayDSound(textID)` "Unrecognize command" (the data fault of §6; the original quits there too) |

The run is clean under AddressSanitizer and UndefinedBehaviorSanitizer (no leaks).

## 8. Not yet traced

- `-=` [0x41e480] (assumed symmetric to `+=`), element access helper [0x41e3d0]; whether `<`/`>`
  compare signed when the right operand is unsigned (the port: unsigned only if the left one is).
- `Debug` 0x4124d0, `LoadGroup` 0x412750 (group precompile, scripts in groups), `SetDisplayMode`
  0x411ee0, `PrintBuffer` 0x4121e0, `CloseGroup` timing.
- Arguments passed by the page-event wrappers (key code, mouse x/y) 0x410930…0x411300 and by
  component events 0x42a850; the `CVarStorage` backend (M5).
- Oracle check: run selected handlers in the original under Wine and compare variable values (M5).
