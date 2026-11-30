#!/usr/bin/env python3
"""Reference reimplementation of the script "precompiler" (load-time passes) of WSMatem.exe.

    python3 -I tools/script_pre.py check work/iso/DATA   # recompute and compare with every page

The precompiler [code 0x425fd0] runs four passes over a page's script source and produces tables
that are also saved in the page (component event offsets and the "store", docs/formats/bdf.md).
This module reproduces each pass as an algorithm, including its scanning quirks, so its output can
be compared with the stored tables of all pages. Rules: docs/script.md ("Precompiler").
All offsets are byte offsets into the script source (CP1250 bytes).
"""
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

# Characters that continue a word [code 0x417380]: ASCII alnum, '_', '"' and the CP1250 Polish letters.
WORD = set(b'0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz_"') | {
    0xB9, 0xA5, 0xCA, 0xEA, 0xD3, 0xF3, 0x8C, 0x9C, 0xA3, 0xB3, 0xAF, 0xBF, 0x8F, 0x9F, 0xC6, 0xE6,
    0xD1, 0xF1}
OPS = set(b'*/+-=&|!~^<>')
WS = set(b' \t\n\r')

KEYWORDS = [b'break', b'continue', b'else', b'switch', b'case', b'default', b'if', b'return', b'while']
TYPES = [b'char', b'int', b'long', b'float', b'unsigned', b'UINT', b'BYTE', b'BOOL', b'void',
         b'CString', b'CRect', b'CVarStorage']
EVENTS = [b'OnTimer', b'OnKeyDown', b'OnKeyUp', b'OnLButtonDown', b'OnLButtonUp', b'OnRButtonDown',
          b'OnRButtonUp', b'OnClosePage', b'OnOpenPage', b'OnMouseMoveStart', b'OnMouseMoveStop']
BUILTINS = [b'MessageBox', b'Random', b'FadeScreen', b'LoadPage', b'Exit', b'SetTimer', b'SetCursor',
            b'CreateDirectSound', b'ReleaseDirectSound', b'EnableScreen', b'DisableScreen',
            b'ShowBuffer', b'IsProject', b'Debug', b'LoadGroup', b'CloseGroup', b'SetDisplayMode',
            b'PrintBuffer']


class PrecompileError(Exception):
    pass


def u32(v):
    return v & 0xffffffff


class Src:
    def __init__(self, data):
        self.s = data
        self.end = len(data)

    # FUN_004107e0: skip one comment starting at pos. Returns (ok, pos).
    def skip_comment(self, pos):
        s, end = self.s, self.end
        if s[pos] != 0x2f:
            return True, pos
        if pos + 1 < end and s[pos + 1] == 0x2a:
            pos += 2
            if pos < end:
                while not (s[pos] == 0x2a and pos + 1 < end and s[pos + 1] == 0x2f):
                    pos += 1
                    if pos >= end:
                        return False, pos
                return True, pos + 2
            return False, pos
        if pos + 1 < end and s[pos + 1] == 0x2f:
            pos += 2
            while pos < end:
                if s[pos] == 0x0a:
                    return True, pos
                pos += 1
            return False, pos
        return True, pos

    # Inline tokenizer used by the passes: token length at pos and the "next char" c.
    # Word run; else operator run (not stopping at '='); else length 1 and c = the char itself.
    # After a word/operator run, spaces and tabs (not newlines) are skipped to find c.
    def pass_token(self, pos):
        s, end = self.s, self.end
        c = s[pos]
        if c in (0x20, 0x09, 0x0a, 0x0d):
            return 0, 0
        p, n = pos, 0
        while p < end and s[p] in WORD:
            p += 1
            n += 1
        if n == 0:
            while p < end and s[p] in OPS:
                p += 1
                n += 1
            if n == 0:
                return 1, s[p]
        while p < end and s[p] in (0x20, 0x09):
            p += 1
        return n, (s[p] if p < end else 0)

    # FUN_00417380: skip whitespace/comments, then token length; returns (char, pos, len).
    # char is the byte after a word/operator token, or the byte itself for punctuation; -1 at end.
    def peek(self, pos):
        s, end = self.s, self.end
        if pos >= end:
            return -1, pos, 0
        while True:
            if s[pos] == 0x2f and pos + 1 < end and s[pos + 1] == 0x2a:
                pos += 2
                if pos >= end:
                    raise PrecompileError('Unexpected end of file found. Comment error')
                while not (s[pos] == 0x2a and pos + 1 < end and s[pos + 1] == 0x2f):
                    pos += 1
                    if pos >= end:
                        raise PrecompileError('Unexpected end of file found. Comment error')
                pos += 2
            elif s[pos] == 0x2f and pos + 1 < end and s[pos + 1] == 0x2f:
                pos += 2
                if pos >= end:
                    raise PrecompileError('Unexpected end of file found. Comment error')
                while s[pos] != 0x0a:
                    pos += 1
                    if pos >= end:
                        raise PrecompileError('Unexpected end of file found. Comment error')
            if pos >= end:
                return -1, pos, 0
            if s[pos] in WS:
                pos += 1
                if pos >= end:
                    return -1, pos, 0
                continue
            break
        p, n = pos, 0
        while p < end and s[p] in WORD:
            p += 1
            n += 1
        if n == 0:
            while p < end and s[p] in OPS:
                n += 1
                if s[p] == 0x3d:
                    p += 1
                    break
                p += 1
            if n == 0:
                return s[p], pos, 1
        if p >= end:
            return -1, pos, n
        return s[p], pos, n

    def match(self, pos, n, table):
        """FUN_004101f0: index of the table entry equal to the n bytes at pos, or -1."""
        tok = self.s[pos:pos + n]
        for i, w in enumerate(table):
            if len(w) == n and tok == w:
                return i
        return -1

    def paren(self, pos):
        """FUN_00412bb0 (as used here): skip whitespace/comments, expect '(', return the position
        of the matching ')' counted on raw bytes."""
        _, pos, _ = self.peek(pos)
        if pos >= self.end or self.s[pos] != 0x28:
            raise PrecompileError('Function argument error')
        depth, p = 0, pos
        while p < self.end:
            if self.s[p] == 0x28:
                depth += 1
            if self.s[p] == 0x29:
                depth -= 1
                if depth == 0:
                    return p
            p += 1
        raise PrecompileError("Unexpected end of file. Can't find function argument")

    def int_literal(self, pos):
        """Case label value: the evaluator on an integer literal (all 17 893 labels on the disc
        are -?[0-9]+) [code 0x41b2b0]. Returns (value, pos at the ':')."""
        _, pos, _ = self.peek(pos)
        p = pos
        if self.s[p] == 0x2d:
            p += 1
        q = p
        while q < self.end and 0x30 <= self.s[q] <= 0x39:
            q += 1
        if q == p:
            raise PrecompileError('case label is not an integer literal (unsupported here)')
        v = int(self.s[pos:q])
        _, q, _ = self.peek(q)
        return u32(v), q


def pass1_events(src, components):
    """Pass 1 [code 0x4266b0]: bind `Component.Event` to the source offset after the event name.
    components: list of (name bytes, [event name bytes]): the page's components, then those of the
    loaded group, which are named "Group.<name>" [data]. Returns {(comp index, event index): offset}."""
    out = {}
    s, end = src.s, src.end
    pos = 0
    while pos < end:
        ok, pos = src.skip_comment(pos)
        if ok and pos < end:
            n, c = src.pass_token(pos)
            if c == 0x2e and s[pos:pos + n] == b'Group.'[:n]:
                # "Group.<name>": the token is extended over the dot and the following word
                # (stopping at the next '.'); group components are matched against it, so the
                # page components never see <name> [code 0x4268c0].
                n += 1
                while pos + n < end and s[pos + n] in WORD:
                    n += 1
            if c == 0x2e:
                # same matching for both kinds: a page token (one word) cannot equal a group
                # component name and vice versa, so one list serves both branches
                for ci, (name, events) in enumerate(components):
                    if len(name) == n and s[pos:pos + n] == name:
                        pos = pos + n + 1
                        if pos < end and s[pos] not in WS:
                            p, n2 = pos, 0
                            while p < end and s[p] in WORD:
                                p += 1
                                n2 += 1
                            if n2 == 0:
                                while p < end and s[p] in OPS:
                                    p += 1
                                    n2 += 1
                                if n2 == 0:
                                    n2 = 1
                        else:
                            n2 = 0
                        n = n2
                        for ei, ev in enumerate(events):
                            if len(ev) == n and s[pos:pos + n] == ev:
                                out[(ci, ei)] = pos + n
            pos += n
        pos += 1
    return out


def pass2_switches(src):
    """Pass 2 [code 0x426150]: switch tables. Returns list of dicts with start ('{' offset),
    cases [(value u32, offset)], end, default (0 if none), in discovery order."""
    s, end = src.s, src.end
    tables = []
    cur = None
    depth = 0
    restart = 0
    pos = 0
    while True:
        ok, pos = src.skip_comment(pos)
        if ok:
            n, c = src.pass_token(pos)
            handled = False
            if c == 0x28:
                kw = src.match(pos, n, KEYWORDS)
                if kw == 3 and cur is None:
                    pos += n
                    close = src.paren(pos)
                    pos = close + 1 if s[close] == 0x29 else close
                    ch, pos, _ = src.peek(pos)
                    if ch != 0x7b:
                        raise PrecompileError("Syntax error: Missing '{'")
                    if len(tables) > 99:
                        raise PrecompileError('Too many switches')
                    cur = {'start': pos, 'cases': [], 'end': 0, 'default': 0}
                    depth = 1
                    restart = pos + 1
                    pos = restart
                    handled = True
            elif c == 0x7b:
                if cur is not None:
                    depth += 1
            elif c == 0x7d:
                if cur is not None:
                    depth -= 1
                    if depth == 0:
                        pos += 1
                        _, pos, n = src.peek(pos)
                        cur['end'] = pos
                        tables.append(cur)
                        cur = None
                        pos = restart
            elif cur is not None and depth == 1:
                kw = src.match(pos, n, KEYWORDS)
                if kw == 4:
                    pos += n
                    value, pos = src.int_literal(pos)
                    ch, pos, _ = src.peek(pos)
                    if ch != 0x3a:
                        raise PrecompileError("Syntax error: Missing ':'")
                    pos += 1
                    _, pos, _ = src.peek(pos)
                    cur['cases'].append((value, pos))
                    pos -= 1
                    handled = True
                elif kw == 5:
                    pos += n
                    ch, pos, n = src.peek(pos)
                    if ch != 0x3a:
                        raise PrecompileError("Syntax error: Missing ':'")
                    pos += 1
                    _, pos, n = src.peek(pos)
                    cur['default'] = pos
            if not handled:
                pos += n
        pos += 1
        if pos >= end:
            break
    if cur is not None:
        raise PrecompileError("Unexpected end of file: Missing '}' in switch")
    return tables


def _handler_args(src, pos, n, argtype, err):
    """Common tail of OnKeyDown/OnKeyUp/OnClosePage: '(' type word ')' '{' (empty body -> 0)."""
    pos += n
    ch, pos, n = src.peek(pos)
    if ch != 0x28:
        raise PrecompileError("Syntax error: Missing '(' or ')' or '{' or '}'")
    off = pos
    if src.s[pos + 1:pos + 1 + len(argtype)] != argtype:
        raise PrecompileError(err)
    pos = pos + 1 + len(argtype)
    return off, pos


def pass3_handlers(src):
    """Pass 3 [code 0x427130]: page event handlers. Returns dict event name -> offset (0 = none)."""
    s, end = src.s, src.end
    h = {e: 0 for e in EVENTS}
    seen_close = False
    pos = 0
    while pos < end:
        ok, pos = src.skip_comment(pos)
        if not ok:
            break
        n, c = src.pass_token(pos)
        if c == 0x28:
            ev = src.match(pos, n, EVENTS)
            name = EVENTS[ev] if ev >= 0 else None
            if name in (b'OnTimer', b'OnMouseMoveStart', b'OnMouseMoveStop'):
                if h[name]:
                    raise PrecompileError(f'Too many {name.decode()}() functions')
                pos += n
                ch, pos, n = src.peek(pos)
                if ch != 0x28:
                    raise PrecompileError("Syntax error: Missing '(' or ')' or '{' or '}'")
                h[name] = pos
                pos += 1
            elif name in (b'OnKeyDown', b'OnKeyUp', b'OnClosePage'):
                if name == b'OnClosePage':
                    seen_close = True
                if h[name]:
                    raise PrecompileError(f'Too many {name.decode()}() functions')
                argtype = b'void' if name == b'OnClosePage' else b'UINT'
                off, pos = _handler_args(src, pos, n, argtype, f'Fun {name.decode()} argument error')
                h[name] = off
                if name != b'OnClosePage':
                    ch, pos, n = src.peek(pos)
                    if ch < 0:
                        raise PrecompileError("Syntax error: Missing '(' or ')' or '{' or '}'")
                    n2, _ = src.pass_token(pos)
                    pos += n2
                ch, pos, n = src.peek(pos)
                if ch != 0x29:
                    raise PrecompileError("Syntax error: Missing '(' or ')' or '{' or '}'")
                pos += 1
                ch, pos, n = src.peek(pos)
                if ch != 0x7b:
                    raise PrecompileError("Syntax error: Missing '(' or ')' or '{' or '}'")
                pos += 1
                ch, pos, n = src.peek(pos)
                if ch == 0x7d:
                    h[name] = 0
            elif name in (b'OnLButtonDown', b'OnLButtonUp', b'OnRButtonDown', b'OnRButtonUp'):
                if h[name]:
                    raise PrecompileError(f'Too many {name.decode()}() functions')
                pos, n = _mouse_handler(src, pos, n, h, name)
            elif name == b'OnOpenPage':
                if h[name]:
                    raise PrecompileError('Too many OnOpenPage() functions')
                pos += n
                close = src.paren(pos)
                pos = close + 1
                ch, pos, n = src.peek(pos)
                if ch != 0x7b:
                    raise PrecompileError("Syntax error: Missing '{'")
                pos += 1
                _, pos, n = src.peek(pos)
                h[name] = pos
        pos = pos + n + 1
    if not h[b'OnOpenPage']:
        raise PrecompileError("Can't find OnOpenPage() function")
    if not seen_close:
        raise PrecompileError("Can't find OnClosePage() function")
    return h


def _mouse_handler(src, pos, n, h, name):
    """FUN_00426eb0: '(' 'int' word ',' 'int' word ')' '{' (empty body -> 0)."""
    pos += n
    ch, pos, n = src.peek(pos)
    if ch != 0x28:
        raise PrecompileError('Syntax error')
    h[name] = pos
    pos += 1
    for i in range(2):
        ch, pos, n = src.peek(pos)
        if ch < 0:
            raise PrecompileError('Syntax error')
        if src.s[pos:pos + 3] != b'int':
            h[name] = 0
            raise PrecompileError('Function argument error')
        pos += 3
        ch, pos, n = src.peek(pos)
        if ch < 0:
            raise PrecompileError('Syntax error')
        n2, _ = src.pass_token(pos)
        pos += n2
        ch, pos, n = src.peek(pos)
        if ch != (0x2c if i == 0 else 0x29):
            h[name] = 0
            raise PrecompileError('Syntax error')
        pos += 1
    ch, pos, n = src.peek(pos)
    if ch != 0x7b:
        raise PrecompileError('Syntax error')
    pos += 1
    ch, pos, n = src.peek(pos)
    if ch == 0x7d:
        h[name] = 0
    return pos, n


def pass4_functions(src):
    """Pass 4 [code 0x427a80]: user functions `<type> name(` where name is neither a built-in nor
    an event. Returns [(offset of name, type index)], at most 100."""
    s, end = src.s, src.end
    out = []
    pos = 0
    while pos < end:
        ok, pos = src.skip_comment(pos)
        if not ok:
            break
        n, _ = src.pass_token(pos) if pos < end else (0, 0)
        if pos < end and s[pos] in WORD:
            t = src.match(pos, n, TYPES)
            if t >= 0:
                pos += n
                ch, pos, _ = src.peek(pos)
                if ch < 0:
                    break
                n, c = src.pass_token(pos)
                if c == 0x28 and src.match(pos, n, BUILTINS) == -1 and \
                        src.match(pos, n, EVENTS) == -1 and len(out) < 100:
                    out.append((pos, t))
            pos += n
        pos += 1
    return out


def precompile(script, components):
    src = Src(script)
    return {'events': pass1_events(src, components), 'switches': pass2_switches(src),
            'handlers': pass3_handlers(src), 'functions': pass4_functions(src)}


def compare(page):
    """Compares a page's stored tables with the recomputed ones. Returns list of mismatch texts."""
    import struct
    comps = [(c['name'], [e['name'] for e in c['events']]) for c in page['components']]
    r = precompile(page['script'], comps)
    bad = []
    for ci, c in enumerate(page['components']):
        for ei, e in enumerate(c['events']):
            want = r['events'].get((ci, ei), 0)
            if e['e0'] != want:
                bad.append(f'event {c["name"].decode()}.{e["name"].decode()}: stored {e["e0"]} computed {want}')
    st = page['store']
    hmap = {'s30': b'OnClosePage', 's34': b'OnOpenPage', 's38': b'OnTimer', 's3c': b'OnKeyDown',
            's44': b'OnLButtonDown', 's48': b'OnLButtonUp', 's4c': b'OnRButtonDown',
            's50': b'OnRButtonUp', 's54': b'OnMouseMoveStart', 's58': b'OnMouseMoveStop'}
    for k, ev in hmap.items():
        if k in st and st[k] != r['handlers'][ev]:
            bad.append(f'handler {ev.decode()}: stored {st[k]} computed {r["handlers"][ev]}')
    if len(st['entries']) != len(r['switches']):
        bad.append(f'switch count: stored {len(st["entries"])} computed {len(r["switches"])}')
    for i, (e, t) in enumerate(zip(st['entries'], r['switches'])):
        got = (e['e0'], e['e0c'], e['e10'], list(e['pairs']))
        want = (t['start'], t['end'], t['default'], t['cases'])
        if got != want:
            bad.append(f'switch {i}: stored {got[:3]} {got[3][:3]} computed {want[:3]} {want[3][:3]}')
            break
    fa = list(struct.unpack(f'<{len(st["table_a"]) // 4}I', st['table_a']))
    fb = list(struct.unpack(f'<{len(st["table_b"]) // 4}I', st['table_b']))
    if list(zip(fa, fb)) != r['functions']:
        bad.append(f'functions: stored {list(zip(fa, fb))[:4]}.. ({len(fa)}) computed '
                   f'{r["functions"][:4]}.. ({len(r["functions"])})')
    return bad


def dump_lines(page):
    """Canonical text of the recomputed tables (compared with the C precompiler's output)."""
    comps = [(c['name'], [e['name'] for e in c['events']]) for c in page['components']]
    try:
        r = precompile(page['script'], comps)
    except PrecompileError as e:
        return [f'error: {e}']
    out = ['handlers: ' + ' '.join(f'{e.decode()}={r["handlers"][e]}' for e in EVENTS)]
    for (ci, ei), off in sorted(r['events'].items()):
        out.append(f'event {ci} {ei} {off}')
    for i, t in enumerate(r['switches']):
        out.append(f'switch {i} {t["start"]} {t["end"]} {t["default"]}')
        out += [f'  case {v} {o}' for v, o in t['cases']]
    out += [f'function {o} {t}' for o, t in r['functions']]
    return out


def main(argv):
    import bdf
    if len(argv) == 4 and argv[1] == 'dumpall':
        for name in sorted(os.listdir(argv[2])):
            data = open(os.path.join(argv[2], name), 'rb').read()
            if name.upper().endswith('.BDF') and data[:2] != b'MZ':
                with open(os.path.join(argv[3], name.upper() + '.pre.txt'), 'w', newline='\n') as f:
                    f.write('\n'.join(dump_lines(bdf.read_bdf(data))) + '\n')
        return 0
    if len(argv) != 3 or argv[1] != 'check':
        print(__doc__)
        return 2
    ok = bad = 0
    for name in sorted(os.listdir(argv[2])):
        if not name.upper().endswith('.BDF'):
            continue
        data = open(os.path.join(argv[2], name), 'rb').read()
        if data[:2] == b'MZ':
            continue
        page = bdf.read_bdf(data)
        try:
            mism = compare(page)
        except PrecompileError as e:
            mism = [f'precompile error: {e}']
        if mism:
            bad += 1
            print(f'DIFF {name}: ' + '; '.join(mism[:3]))
        else:
            ok += 1
    print(f'{ok} pages match the stored tables, {bad} differ')
    return 1 if bad else 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
