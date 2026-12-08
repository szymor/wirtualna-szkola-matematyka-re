#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The task pages by game unit (docs/tasks.md, PORTING_PLAN.md M9.1).

    python3 -I tools/tasks.py work/iso/DATA            # one row per game unit (Markdown)
    python3 -I tools/tasks.py work/iso/DATA --pages    # one row per page

A task page is DATA/14_<town>_<stop>_<n>.BDF (175 pages, 45 stops). A *game unit* is the pages of
one stop that take the child's answer through the same inputs, read from the page's own script
(handlers of the shared group `grp.grp` — the robot, the vehicle, the counter character — are left
out, they are the same on every page):
  type          an EditBox (typed answer; TextEqalMask / Enter / OnKeyUp check it)
  keys          OnKeyUp without an EditBox (digit keys, the answer shown in a TextHolder)
  drag          a Sprite_Holder.MouseDrop handler (sprites dragged and dropped)
  click-sprite  Sprite_Holder clicks without dragging
  click-hotspot, click-bitmap, click-video, click-text (Text_Holder.ClickOnText),
  click-multibmp, draw-region (Region_Holder.NewRegion: free-hand regions), page-click
  (OnLButtonDown/Up on the page itself).
"Random" lists the page's functions that call Random(), OnOpenPage and OnTimer included (the
shared PlayVideo picks its idle videos at random on every page and is not listed). "Scenario" lists the scenarios in
tools/wine/scenarios that start on one of the unit's pages.
"""
import collections
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import bdf  # noqa: E402

SHARED = {'OnOpenPage', 'PlayVideo', 'SetFaces', 'PoczatekGry', 'KoniecGry', 'OnTimer', 'OnClosePage', 'OnKeyDown'}
PAGE_INPUT = {'OnLButtonUp', 'OnLButtonDown'}


def functions(src):
    """name -> source of each top-level function or handler (comments removed)."""
    # definitions start in the first column (statements inside them are indented)
    pos = [(m.start(), m.group(1)) for m in
           re.finditer(r'^(?:void |int |BOOL )?([A-Za-z_][\w.]*)\s*\([^;{]*?\)\s*\{', src, re.M)
           if m.group(1) not in ('if', 'while', 'switch', 'return')]
    out = {}
    for k, (p, name) in enumerate(pos):
        out[name] = src[p:pos[k + 1][0] if k + 1 < len(pos) else len(src)]
    return out


def page_info(path):
    d = bdf.read_bdf(open(path, 'rb').read())
    src = re.sub(r'//[^\n]*', '', d['script'].decode('cp1250', 'replace'))
    f = functions(src)
    own = {k: v for k, v in f.items() if k not in SHARED and not k.startswith('Group.')}
    ev = {k for k in own if '.' in k}
    cls = {c['class'] for c in d['components']}
    inp = []
    if 'EditBox' in cls:
        inp.append('type')
    elif 'OnKeyUp' in own:
        inp.append('keys')
    if 'Sprite_Holder.MouseDrop' in ev:
        inp.append('drag')
    elif {'Sprite_Holder.MouseClickOnUp', 'Sprite_Holder.MouseClickOnDown'} & ev:
        inp.append('click-sprite')
    for name, handlers in (('click-hotspot', ('HotSpot_Holder.LeftButtonClickOn', 'HotSpot_Holder.LeftButtonClickOnUp')),
                           ('click-bitmap', ('Bitmap_Holder.MouseClickOnDown',)),
                           ('click-video', ('Transparent_Video_Holder.MouseClickOnDown',)),
                           ('click-text', ('Text_Holder.ClickOnText',)),
                           ('click-multibmp', ('MultiBitmap.MouseClickOnDown',)),
                           ('draw-region', ('Region_Holder.NewRegion',))):
        if ev & set(handlers):
            inp.append(name)
    if PAGE_INPUT & set(own):
        inp.append('page-click')
    task = re.search(r'currentTask\s*=\s*(\d+)', src)
    return {'input': '+'.join(inp) or 'none', 'task': int(task.group(1)) if task else None,
            'random': sorted(k for k, v in f.items() if 'Random(' in v and k != 'PlayVideo' and not k.startswith('Group.'))}


def scenarios(root):
    d = os.path.join(root, 'tools', 'wine', 'scenarios')
    out = collections.defaultdict(list)
    for n in sorted(os.listdir(d)):
        if n.endswith('.scn'):
            for line in open(os.path.join(d, n)):
                m = re.match(r'page\s+(\S+)\.BDF', line.strip(), re.I)
                if m:
                    out[m.group(1).upper()].append(n[:-4])
    return out


def main(argv):
    if len(argv) not in (2, 3) or (len(argv) == 3 and argv[2] != '--pages'):
        sys.exit(__doc__)
    data = argv[1]
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    scn = scenarios(root)
    pages = sorted(n[:-4].upper() for n in os.listdir(data) if re.match(r'14_.*\.BDF$', n, re.I))
    info = {p: page_info(os.path.join(data, p + '.BDF')) for p in pages}
    if len(argv) == 3:
        print('| Page | Task | Input | Random | Scenario |')
        print('|---|---|---|---|---|')
        for p in pages:
            i = info[p]
            print('| %s | %s | %s | %s | %s |' % (p, i['task'], i['input'], ', '.join(i['random']), ', '.join(scn.get(p, []))))
        return 0
    units = collections.OrderedDict()
    for p in pages:
        units.setdefault(('_'.join(p.split('_')[:3]), info[p]['input']), []).append(p)
    print('| Stop | Input | Pages | Tasks | Random | Scenario |')
    print('|---|---|---|---|---|---|')
    covered = 0
    for (stop, inp), ps in units.items():
        rnd = sorted({f for p in ps for f in info[p]['random']})
        sc = sorted({s for p in ps for s in scn.get(p, [])})
        covered += bool(sc)
        print('| %s | %s | %s | %s | %s | %s |' % (stop, inp, ' '.join(p.split('_')[3] for p in ps),
                                                ' '.join(str(info[p]['task']) for p in ps), ', '.join(rnd), ', '.join(sc)))
    print('\n%d pages, %d stops, %d game units, %d with a scenario' %
          (len(pages), len({s for s, _ in units}), len(units), covered))
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv))
