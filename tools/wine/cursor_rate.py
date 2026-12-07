#!/usr/bin/env python3
"""The animated pointer's rate against Wine (scenario cursor_rate, run first with
`scenario.py wine OUT cursor_rate`):

  tools/wine/cursor_rate.py OUT

The original advances an animated cursor one frame on every WM_TIMER [WSMatem 0x40ccc0]; on PAGE3
only the housekeeping timer runs (100 ms). Each Wine shot's pointer (a crop around it) is looked up
among the port's frames at 10 ms steps near the same moment (Pv + the shot's time after Tv); the
offset of the nearest identical frame is printed per shot. Equal rates give a constant offset
(within the shots' own timing jitter); a different rate gives a drift, reported in ms per second.
"""
import os
import shutil
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import scenario  # noqa: E402

BOX = 24  # half the crop around the pointer


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    from PIL import Image
    out = os.path.abspath(sys.argv[1])
    sc = scenario.parse('cursor_rate')
    tv, acts = scenario.read_log(out, 'cursor_rate')
    if tv is None:
        sys.exit('no Wine run of cursor_rate in ' + out)
    shots = [(s, a[0]) for s, w, a in acts if w == 'shot']
    moves = [(s, a) for s, w, a in acts if w == 'move']
    px, py = (int(moves[-1][1][0]), int(moves[-1][1][1])) if moves else scenario.PARK
    tmp = scenario.scratch(out)
    try:
        pv = scenario.port_pv(sc, tmp)
        d = os.path.join(tmp, 'run')
        os.makedirs(os.path.join(d, 'save'))
        args = [a for a in scenario.port_args(sc, acts, pv) if True]
        while '--only' in args:
            i = args.index('--only')
            del args[i:i + 3]
        t0, t1 = pv + shots[0][0] - 1.5, pv + shots[-1][0] + 1.5
        subprocess.run([os.path.join(scenario.ROOT, 'build', 'wsm'), '--headless', os.path.join(scenario.ROOT, 'YDP_WS_MAT.iso'),
                        '--out', d, '--save', os.path.join(d, 'save'), '--goto', sc['page'], '--until', '%.2f' % t1,
                        '--every', '0.01', '--only', '%.2f' % t0, '%.2f' % t1, '--rest', str(scenario.PARK[0]),
                        str(scenario.PARK[1])] + args, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=600)
        box = (px - BOX, py - BOX, px + BOX, py + BOX)
        frames = {}
        for f in os.listdir(d):
            if f.startswith('t-') and f.endswith('ms.bmp'):
                frames[int(f[2:-6])] = Image.open(os.path.join(d, f)).convert('RGB').crop(box).tobytes()
        offs = []
        prev = None
        for s, sid in shots:
            w = Image.open(os.path.join(out, 'wine', 'cursor_rate', sid + '.png')).convert('RGB').crop(box).tobytes()
            c = (pv + s) * 1000
            if prev is not None:
                c += prev  # follow the offset found so far (the cycle repeats)
            cand = sorted((abs(ms - c), ms) for ms, b in frames.items() if b == w)
            if not cand:
                print('%s %7.3f no identical port frame' % (sid, s))
                continue
            ms = cand[0][1]
            off = ms - (pv + s) * 1000
            prev = off
            offs.append((s, off))
            print('%s %7.3f  port %6d ms  offset %+5d ms' % (sid, s, ms, off))
        if len(offs) >= 2:
            n = len(offs)
            mx = sum(s for s, _ in offs) / n
            my = sum(o for _, o in offs) / n
            sxx = sum((s - mx) ** 2 for s, _ in offs)
            slope = sum((s - mx) * (o - my) for s, o in offs) / sxx if sxx else 0
            spread = max(o for _, o in offs) - min(o for _, o in offs)
            print('%d of %d shots matched; offset spread %d ms; drift %+.1f ms per second' %
                  (n, len(shots), spread, slope))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


if __name__ == '__main__':
    main()
