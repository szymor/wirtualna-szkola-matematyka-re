#!/usr/bin/env python3
"""Sound starts against Wine: which sounds start, and when.

  SCN_TRACE=+timestamp,+dsound tools/wine/scenario.py wine OUT NAME   (Wine run with the trace)
  tools/wine/scenario.py port OUT NAME                                 (best seed)
  tools/wine/sound_events.py OUT NAME

Wine's DirectSound trace gives every buffer's size (DirectSoundDevice_CreateSoundBuffer
bufferbytes=, then "Created buffer at") and every IDirectSoundBufferImpl_Play (looping flag 1):
- a looping ring of RING bytes streams a sample larger than the ring (Sound.dll): "stream";
- a CHUNK-byte buffer is one second of a TransparentVideo soundtrack, played chunk by chunk;
- any other buffer is a sample of that many bytes.
The port logs its starts ("sound start i N bytes [loop]", "sound start video N bytes D ms") with
the virtual time; a sample larger than RING is a "stream", a video start must meet a Wine chunk,
and Wine's further chunks while that soundtrack runs are its continuation. Both lists are put on
one clock by their first common event and matched by kind (and size) within TOL; what is left on
either side is printed.
"""
import os
import re
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import scenario  # noqa: E402

RING = 264600
CHUNK = 132300  # the soundtrack's one-second chunk buffers
TOL = 0.30
REANCHOR = 1.5   # a page change may shift Wine's clock (W1: its movies end at other times)
SIZE_TOL = 64    # bytes: Wine's ACM sizes MS-ADPCM buffers a few samples longer than the data


def wine_events(path):
    size = {}
    pending = None
    ev = []
    for line in open(path, errors='replace'):
        m = re.match(r'([\d.]+):\w+:trace:dsound:(\w+) (.*)', line)
        if not m:
            continue
        t, fn, rest = float(m.group(1)), m.group(2), m.group(3)
        if fn == 'DirectSoundDevice_CreateSoundBuffer':
            b = re.match(r'\(bufferbytes=(\d+)\)', rest)
            if b:
                pending = int(b.group(1))
        elif fn == 'secondarybuffer_create':
            b = re.match(r'Created buffer at (\w+)', rest)
            if b and pending is not None:
                size[b.group(1)] = pending
                pending = None
        elif fn == 'IDirectSoundBufferImpl_Play':
            b = re.match(r'\((\w+),\w+,\w+,(\w+)\)', rest)
            if b and b.group(1) in size:
                n, loop = size[b.group(1)], int(b.group(2), 16) & 1
                if n == RING and loop:
                    ev.append((t, 'stream'))
                elif n == CHUNK:
                    ev.append((t, 'video'))
                else:
                    ev.append((t, '%d%s' % (n, ' loop' if loop else '')))
    return ev


def port_events(out, name):
    sc = scenario.parse(name)
    tv, acts = scenario.read_log(out, name)
    seed = int(open(os.path.join(out, 'port', name + '.txt')).read().split()[1])
    tmp = scenario.scratch(out)
    try:
        pv = scenario.port_pv(sc, tmp)
        save = os.path.join(tmp, 'save')
        os.makedirs(save)
        scenario.put_state(scenario.start_state(out, sc), save)
        args = scenario.port_args(sc, acts, pv)
        while '--only' in args:
            i = args.index('--only')
            del args[i:i + 3]
        r = subprocess.run([os.path.join(scenario.ROOT, 'build', 'wsm'), '--headless',
                            os.path.join(scenario.ROOT, 'YDP_WS_MAT.iso'), '--out', tmp, '--save', save, '--goto',
                            sc['page'], '--seed', str(seed), '--until', '%.2f' % (pv + sc['end']), '--every', '1000',
                            '--rest', str(scenario.PARK[0]), str(scenario.PARK[1])] + args,
                           capture_output=True, text=True, timeout=1200)
    finally:
        import shutil
        shutil.rmtree(tmp, ignore_errors=True)
    ev = []
    for line in r.stderr.splitlines():
        m = re.match(r'\s*([\d.]+) sound start video \d+ bytes (\d+) ms', line)
        if m:
            ev.append((float(m.group(1)), 'video', int(m.group(2)) / 1000))
            continue
        m = re.match(r'\s*([\d.]+) sound start \d+ (\d+) bytes( loop)?', line)
        if m:
            n = int(m.group(2))
            ev.append((float(m.group(1)), 'stream' if n > RING else '%d%s' % (n, ' loop' if m.group(3) else ''), 0))
    return ev


def same(kp, kw):
    """Port kind against Wine kind: a soundtrack meets a chunk or a ring (a 3 s soundtrack is played
    as one buffer of the ring's size); samples by size within SIZE_TOL."""
    if kp == 'video':
        return kw in ('video', 'stream')
    if kp == 'stream' or kw in ('video', 'stream'):
        return kp == kw
    np_, lp = kp.split(' ')[0], kp.endswith('loop')
    nw, lw = kw.split(' ')[0], kw.endswith('loop')
    return lp == lw and abs(int(np_) - int(nw)) <= SIZE_TOL


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    out, name = os.path.abspath(sys.argv[1]), sys.argv[2]
    w = wine_events(os.path.join(out, 'wine', name, 'trace.log'))
    p = port_events(out, name)
    if not w or not p:  # noqa
        sys.exit('no events (Wine %d, port %d)' % (len(w), len(p)))
    # one clock: the first port event's kind, its first occurrence in Wine
    off = None
    for tw, kw in w:
        if same(p[0][1], kw):
            off = tw - p[0][0]
            break
    cont = []  # the port's soundtracks: Wine chunks inside one are its continuation
    if off is None:
        sys.exit('no common first event')
    used = set()
    matched = 0
    for tp, kp, dur in p:
        if kp == 'video':
            cont.append((tp, tp + dur))
        best = None
        for lim in (TOL, REANCHOR):
            for j, (tw, kw) in enumerate(w):
                if j in used or not same(kp, kw):
                    continue
                d = (tw - off) - tp
                if abs(d) <= lim and (best is None or abs(d) < abs(best[1])):
                    best = (j, d)
            if best:
                break
        if best:
            used.add(best[0])
            matched += 1
            kw = w[best[0]][1]
            note = '' if kw.split(' ')[0] == kp.split(' ')[0] else '  (Wine %s)' % kw
            if abs(best[1]) > TOL:
                note += '  re-anchored'
                off += best[1]
                best = (best[0], 0.0)
            print('%8.3f  %-18s Wine %+5d ms%s' % (tp, kp, round(best[1] * 1000), note))
        else:
            print('%8.3f  %-18s NOT IN WINE' % (tp, kp))
    ncont = 0
    for j, (tw, kw) in enumerate(w):
        if j in used:
            continue
        t = tw - off
        if kw == 'video' and any(a < t <= b + TOL for a, b in cont):
            ncont += 1  # a later second of a soundtrack the port started
            continue
        print('%8.3f  %-18s ONLY IN WINE' % (t, kw))
    left = len(w) - matched - ncont
    print('%d port starts, %d Wine starts (%d soundtrack continuations); %d matched within %d ms, %d port and %d Wine left'
          % (len(p), len(w), ncont, matched, TOL * 1000, len(p) - matched, left))


if __name__ == '__main__':
    main()
