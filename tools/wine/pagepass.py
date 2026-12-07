#!/usr/bin/env python3
"""Page-by-page oracle pass (PORTING_PLAN.md M8): opens pages in the original under Wine and in the
port, and compares the screens.

  tools/wine/pagepass.py wine OUT [PAGE...]     shots of the original (default: every page)
  tools/wine/pagepass.py port OUT [PAGE...]     the port's frames, compared with OUT's Wine shots
  tools/wine/pagepass.py report OUT             one line per page, worst first

A screen is a page opened cold (WSM_FIRST_PAGE, see run.sh) with the pointer parked in the bottom
right corner (in Wine moved there at PARK_AT seconds, before the page is up, so the original
sees no mouse move: the port gets `--rest`), shot at SHOTS seconds after Wine starts. Wine's clock and the port's virtual clock
only roughly agree, so each Wine shot is compared with every port frame (every 50 ms) within
WINDOW of its time and the closest one counts; then each region that still differs is compared on
its own with every frame of the window, since independent animations (a sprite's cycle against a
video) start in a phase that depends on how fast Wine loaded the page. A difference left after
that is one the port never shows. The pointer corner (the port draws the pointer, the Wine shots lack it)
is masked.

The original seeds rand() with time(NULL) at start-up, so the port is run with the seeds around
Wine's launch time (OUT/wine/PAGE/launch) and the closest run counts.

Writes OUT/wine/PAGE/tNN.png, OUT/port/PAGE.txt (the seed, then per shot: time, best frame, differing pixels,
bounding box) and OUT/port/PAGE-tNN.png (the best port frame) and -diff.png for shots that differ.
Needs tools/wine/setup.sh run once, Xvfb, xdotool, ImageMagick `import`, Pillow, build/wsm.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
DATA = os.path.join(ROOT, 'work', 'iso', 'DATA')
SHOTS = (3, 5, 8, 12)
WINDOW = (-3.0, 4.0)
STEP = 0.05
PARK = (639, 479)
PARK_AT = (0.8, 1.5, 2.2)
MASK = (600, 440, 640, 480)
DISPLAY = ':79'


def pages(args):
    if args:
        return [a.upper() if a.upper().endswith('.BDF') else a.upper() + '.BDF' for a in args]
    # PAGE7A.BDF is not a page: a copy of DIRS.EXE for a copy-protection check (RE_NOTES)
    return sorted(f for f in os.listdir(DATA) if f.upper().endswith('.BDF') and f.upper() != 'PAGE7A.BDF')


def patch_prj(page):
    prj = os.path.join(ROOT, 'work', 'oracle', 'DATA', 'START.PRJ')
    d = open(os.path.join(DATA, 'START.PRJ'), 'rb').read()
    name = page.encode('cp1250')
    os.remove(prj)
    open(prj, 'wb').write(d[:4] + bytes([len(name)]) + name + d[5 + d[4]:])


def restore_prj():
    prj = os.path.join(ROOT, 'work', 'oracle', 'DATA', 'START.PRJ')
    if os.path.exists(prj):
        os.remove(prj)
    os.link(os.path.join(DATA, 'START.PRJ'), prj)


def wine(out, plist):
    env = dict(os.environ, WINEPREFIX=os.path.join(ROOT, 'wineprefix'), WINEDEBUG='-all',
               WINEDLLOVERRIDES='mscoree,mshtml=', DISPLAY=DISPLAY)
    x = subprocess.Popen(['Xvfb', DISPLAY, '-screen', '0', '800x600x24', '-nolisten', 'tcp'],
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    try:
        for page in plist:
            d = os.path.join(out, 'wine', page[:-4])
            if os.path.exists(os.path.join(d, 't%02d.png' % SHOTS[-1])):
                continue
            os.makedirs(d, exist_ok=True)
            patch_prj(page)
            open(os.path.join(d, 'launch'), 'w').write('%d\n' % int(time.time()))
            p = subprocess.Popen(['wine', 'explorer', '/desktop=wsm,640x480', 'C:\\WSMatem\\WSMatem.exe'],
                                 cwd=os.path.join(ROOT, 'wineprefix', 'drive_c', 'WSMatem'), env=env,
                                 stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            t0 = time.monotonic()
            # Wine centres the pointer when its desktop opens: park it again once the window is up
            todo = [(t, 'shot') for t in SHOTS] + [(t, 'park') for t in PARK_AT]
            for t, what in sorted(todo):
                time.sleep(max(0, t0 + t - time.monotonic()))
                if what == 'park':
                    subprocess.run(['xdotool', 'mousemove', str(PARK[0]), str(PARK[1])], env=env)
                    continue
                subprocess.run(['import', '-window', 'root', '-crop', '640x480+0+0',
                                os.path.join(d, 't%02d.png' % t)], env=env, stderr=subprocess.DEVNULL)
            subprocess.run(['wineserver', '-k'], env=env, stderr=subprocess.DEVNULL)
            p.wait()
            print(page, flush=True)
    finally:
        restore_prj()
        x.kill()


def run_port(out, page, seed):
    """One port run of `page` with `seed`: the best frame for each Wine shot."""
    from PIL import Image, ImageChops
    wd = os.path.join(out, 'wine', page[:-4])
    tmp = tempfile.mkdtemp()
    try:
        os.makedirs(os.path.join(tmp, 'save'))
        subprocess.run([os.path.join(ROOT, 'build', 'wsm'), '--headless', os.path.join(ROOT, 'YDP_WS_MAT.iso'),
                        '--out', tmp, '--save', os.path.join(tmp, 'save'), '--goto', page, '--seed', str(seed),
                        '--until', str(SHOTS[-1] + WINDOW[1]), '--every', str(STEP),
                        '--rest', str(PARK[0]), str(PARK[1])],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=600)
        frames = {}
        for f in os.listdir(tmp):
            if f.startswith('t-') and f.endswith('ms.bmp'):
                frames[int(f[2:-6])] = os.path.join(tmp, f)
        cache = {}

        def frame(ms):
            if ms not in cache:
                cache[ms] = Image.open(frames[ms]).convert('RGB')
            return cache[ms]

        res = []
        for t in SHOTS:
            wf = os.path.join(wd, 't%02d.png' % t)
            if not os.path.exists(wf):
                continue
            b = Image.open(wf).convert('RGB').crop((0, 0, 640, 480))
            near = [ms for ms in sorted(frames) if (t + WINDOW[0]) * 1000 <= ms <= (t + WINDOW[1]) * 1000]
            best = None
            for ms in near:
                a = frame(ms)
                dd = ImageChops.difference(a, b).convert('L')
                dd.paste(0, MASK)
                n = 640 * 480 - dd.histogram()[0]
                if best is None or n < best[0]:
                    best = (n, ms, a, dd)
                if n == 0:
                    break
            if best is None:
                res.append((t, None))
                continue
            whole, ms, a, dd = best
            # independent animations: each differing region may match another frame of the window
            parts = dd.copy()
            for r in regions(dd):
                wr = b.crop(r)
                rbest = None
                for m2 in near:
                    d2 = ImageChops.difference(frame(m2).crop(r), wr).convert('L')
                    k = d2.size[0] * d2.size[1] - d2.histogram()[0]
                    if rbest is None or k < rbest[0]:
                        rbest = (k, d2)
                    if k == 0:
                        break
                parts.paste(rbest[1], r[:2])
            parts.paste(0, MASK)
            n = 640 * 480 - parts.histogram()[0]
            res.append((t, (n, ms, parts.getbbox(), a, parts, whole)))
        return res
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def regions(mask, tile=8):
    """Rectangles around the clusters of differing pixels (tiles of `tile` px, touching or one tile
    apart), clipped to the frame."""
    w, h = 640 // tile, 480 // tile
    small = mask.point(lambda v: 255 if v else 0).resize((w, h), 2)  # BOX: any pixel marks the tile
    px = small.load()
    seen = set()
    out = []
    for y in range(h):
        for x in range(w):
            if not px[x, y] or (x, y) in seen:
                continue
            stack = [(x, y)]
            seen.add((x, y))
            x0, y0, x1, y1 = x, y, x, y
            while stack:
                cx, cy = stack.pop()
                x0, y0, x1, y1 = min(x0, cx), min(y0, cy), max(x1, cx), max(y1, cy)
                for nx in range(cx - 2, cx + 3):
                    for ny in range(cy - 2, cy + 3):
                        if 0 <= nx < w and 0 <= ny < h and px[nx, ny] and (nx, ny) not in seen:
                            seen.add((nx, ny))
                            stack.append((nx, ny))
            out.append((x0 * tile, y0 * tile, (x1 + 1) * tile, (y1 + 1) * tile))
    return out


def launch_time(out, page):
    """Unix time Wine was started for the page (the original seeds rand() with time(NULL) when its
    script object is built, 0x40fd45, a second or two later)."""
    d = os.path.join(out, 'wine', page[:-4])
    try:
        return int(open(os.path.join(d, 'launch')).read())
    except OSError:
        return int(os.path.getmtime(os.path.join(d, 't%02d.png' % SHOTS[0]))) - SHOTS[0]


def port_page(args):
    out, page = args
    name = page[:-4]
    l0 = launch_time(out, page)
    best = None
    for seed in (l0 + 1, l0 + 2, l0, l0 + 3, l0 + 4):
        res = run_port(out, page, seed)
        total = sum(b[0] if b else 10 ** 9 for _, b in res)
        if best is None or total < best[0]:
            best = (total, seed, res)
        if total == 0:
            break
    total, seed, res = best
    lines = ['seed %d (launch %+d)' % (seed, seed - l0)]
    for t, b in res:
        if b is None:
            lines.append('t%02d no-frames' % t)
            continue
        n, ms, bbox, a, dd, whole = b
        lines.append('t%02d %6d ms %7d px bbox %s (one frame: %d px)' % (t, ms, n, bbox, whole))
        if n:
            a.save(os.path.join(out, 'port', '%s-t%02d.png' % (name, t)))
            dd.point(lambda v: 255 if v else 0).save(os.path.join(out, 'port', '%s-t%02d-diff.png' % (name, t)))
    open(os.path.join(out, 'port', name + '.txt'), 'w').write('\n'.join(lines) + '\n')
    return name + ' ' + ' '.join(l.split()[3] if 'px' in l else '-' for l in lines[1:])


def port(out, plist):
    import multiprocessing
    os.makedirs(os.path.join(out, 'port'), exist_ok=True)
    todo = [(out, p) for p in plist if os.path.isdir(os.path.join(out, 'wine', p[:-4]))]
    with multiprocessing.Pool(max(1, (os.cpu_count() or 2) - 2)) as pool:
        for line in pool.imap_unordered(port_page, todo):
            print(line, flush=True)


def video_pages():
    """Pages with a VideoHolder: Wine has no Indeo 3 codec and shows the movies black (RE_NOTES W1)."""
    tool = os.path.join(ROOT, 'build', 'wsm-tool')
    img = os.path.join(ROOT, 'YDP_WS_MAT.iso')
    res = set()
    for page in pages([]):
        r = subprocess.run([tool, 'dump', img, 'DATA/' + page], capture_output=True, text=True, errors='replace')
        if 'class: VideoHolder' in r.stdout:
            res.add(page[:-4])
    return res


def report(out):
    from PIL import Image
    video = video_pages()
    rows = []
    for f in sorted(os.listdir(os.path.join(out, 'port'))):
        if not f.endswith('.txt'):
            continue
        px = []
        for l in open(os.path.join(out, 'port', f)):
            w = l.split()
            if w[0] == 'seed':
                continue
            px.append(int(w[3]) if len(w) > 3 and w[4] == 'px' else -1)
        name = f[:-4]
        note = ''
        if name in video:
            note = 'video page (not comparable)'
        else:
            wd = os.path.join(out, 'wine', name)
            flat = [s for s in sorted(os.listdir(wd)) if s.endswith('.png') and
                    Image.open(os.path.join(wd, s)).convert('RGB').getcolors(1)]
            if flat and px and max(px) > 0:
                note = 'Wine shot of one colour: retake (' + ' '.join(flat) + ')'
        rows.append((0 if note else max(px) if px else -1, name, px, note))
    rows.sort(key=lambda r: (-r[0], r[3], r[1]))
    for worst, name, px, note in rows:
        print('%-12s %s  %s' % (name, ' '.join('%7d' % p for p in px), note))
    ok = sum(1 for r in rows if not r[3] and max(r[2], default=-1) == 0)
    print('%d pages: %d identical at every shot, %d video pages, %d to retake' %
          (len(rows), ok, sum(1 for r in rows if r[3].startswith('video')),
           sum(1 for r in rows if r[3].startswith('Wine'))))


def main():
    if len(sys.argv) < 3 or sys.argv[1] not in ('wine', 'port', 'report'):
        sys.exit(__doc__)
    out = os.path.abspath(sys.argv[2])
    if sys.argv[1] == 'wine':
        wine(out, pages(sys.argv[3:]))
    elif sys.argv[1] == 'port':
        port(out, pages(sys.argv[3:]))
    else:
        report(out)


if __name__ == '__main__':
    main()
