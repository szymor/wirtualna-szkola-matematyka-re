#!/usr/bin/env python3
"""Inventory of calls in all scripts, and a static check that every call can be resolved.

    python3 -I tools/script_inventory.py work/iso/DATA

Counts built-in calls, component method calls (Component.Method / Group.Component.Method),
variable method calls (CString/CRect/CVarStorage) and user-function calls; checks that every
Component.Method on a page names a method in that component's stored method table (page
components) or in some group's component (Group.*). Comments are skipped with the same rules as
the interpreter; strings are skipped as "..." spans. Output: a table for docs/script.md.
"""
import collections
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bdf  # noqa: E402
import grp  # noqa: E402
import prj  # noqa: E402
import script_pre as sp  # noqa: E402

CSTRING = [b'GetLength', b'Empty', b'Compare', b'CompareNoCase', b'Format', b'SetString', b'GetString',
           b'SetBufferLength', b'ReleaseBuffer']
CRECT = [b'Width', b'Height', b'PtInRect', b'SetRect', b'InflateRect', b'OffsetRect', b'IntersectRect',
         b'UnionRect', b'left', b'top', b'right', b'bottom']
CVARSTORAGE = [b'OpenStorage', b'CloseStorage', b'EmptyStorage', b'OpenSection', b'CloseSection',
               b'DeleteSection', b'SaveVar', b'LoadVar']


def strip(src):
    """Blank out comments and string literals (keeping offsets) so regexes see only code."""
    out = bytearray(src)
    i, n = 0, len(src)
    while i < n:
        if src[i:i + 2] == b'/*':
            j = src.find(b'*/', i + 2)
            j = n if j < 0 else j + 2
            out[i:j] = b' ' * (j - i)
            i = j
        elif src[i:i + 2] == b'//':
            j = src.find(b'\n', i)
            j = n if j < 0 else j
            out[i:j] = b' ' * (j - i)
            i = j
        elif src[i] == 0x22:
            j = src.find(b'"', i + 1)
            j = n if j < 0 else j + 1
            out[i + 1:j - 1] = b' ' * max(0, j - i - 2)
            i = j
        else:
            i += 1
    return bytes(out)


def main(argv):
    d = argv[1]
    group_methods = set()
    for name in sorted(os.listdir(d)):
        if name.upper().endswith('.GRP'):
            for c in grp.read_grp(open(os.path.join(d, name), 'rb').read())['components']:
                for m in c['methods'] + c['events']:
                    group_methods.add((c['name'], m['name']))
    calls = collections.Counter()
    unresolved = collections.Counter()
    word = rb'[A-Za-z_0-9\xb9\xa5\xca\xea\xd3\xf3\x8c\x9c\xa3\xb3\xaf\xbf\x8f\x9f\xc6\xe6\xd1\xf1]+'
    sources = []
    for name in sorted(os.listdir(d)):
        data = open(os.path.join(d, name), 'rb').read()
        if name.upper().endswith('.BDF') and data[:2] != b'MZ':
            page = bdf.read_bdf(data)
            sources.append((name, page['script'], page['components']))
    sources.append(('START.PRJ', prj.read_prj(open(os.path.join(d, 'START.PRJ'), 'rb').read())['script'], []))
    for name, src, comps in sources:
        code = strip(src)
        methods = {c['name']: {m['name'] for m in c['methods']} for c in comps}
        events = {c['name']: {e['name'] for e in c['events']} for c in comps}
        funcs = {code[o:o + 64].split(b'(')[0].strip() for o, _ in sp.pass4_functions(sp.Src(src))}
        for m in re.finditer(rb'(Group\.)?(' + word + rb')\s*\.\s*(' + word + rb')\s*\(', code):
            g, obj, meth = m.group(1), m.group(2), m.group(3)
            if g:
                calls[('group method', meth)] += 1
                if (b'Group.' + obj, meth) not in group_methods and (obj, meth) not in group_methods \
                        and not any(meth == e for _, e in group_methods):
                    unresolved[('group', obj, meth)] += 1
            elif obj in methods:
                if meth in methods[obj]:
                    calls[('component method', meth)] += 1
                elif meth in events[obj]:
                    calls[('event handler definition', meth)] += 1
                else:
                    unresolved[(name, obj, meth)] += 1
            elif meth in CSTRING:
                calls[('CString', meth)] += 1
            elif meth in CRECT:
                calls[('CRect', meth)] += 1
            elif meth in CVARSTORAGE:
                calls[('CVarStorage', meth)] += 1
            else:
                unresolved[(name, obj, meth)] += 1
        for m in re.finditer(rb'(?<![.\w])(' + word + rb')\s*\(', code):
            w = m.group(1)
            if w in sp.BUILTINS:
                calls[('built-in', w)] += 1
            elif w in sp.EVENTS:
                calls[('page event definition', w)] += 1
            elif w in sp.KEYWORDS or w in sp.TYPES:
                pass
            elif w in funcs:
                calls[('user function', b'*')] += 1
        for m in re.finditer(rb'\.\s*(left|top|right|bottom)\b(?!\s*\()', code):
            calls[('CRect member', m.group(1))] += 1
    kinds = collections.defaultdict(list)
    for (k, w), n in calls.items():
        kinds[k].append((w.decode('cp1250'), n))
    for k in sorted(kinds):
        items = sorted(kinds[k], key=lambda x: -x[1])
        print(f'{k}: ' + ', '.join(f'{w} {n}' for w, n in items))
    print(f'unresolved: {sum(unresolved.values())}')
    for k, n in unresolved.most_common(30):
        print('  ', k, n)
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
