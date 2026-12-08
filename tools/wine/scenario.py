#!/usr/bin/env python3
"""Named screens with input (PORTING_PLAN.md M8): short scripted scenarios (clicks, drags, typing)
played on the original under Wine and on the port, and the screens compared.

  tools/wine/scenario.py wine OUT [NAME...]     play scenarios on the original (default: all)
  tools/wine/scenario.py port OUT [NAME...]     play them on the port, compare with OUT's Wine shots
  tools/wine/scenario.py report OUT             one line per scenario
  tools/wine/scenario.py preview OUT [NAME...]  the port alone at the scenario's times (writing scenarios;
                                                SCN_VARS='NAME ...' prints those variables at each shot)

A scenario is tools/wine/scenarios/NAME.scn, one step per line (`#` starts a comment):

  page PAGE.BDF            the page the program starts at (WSM_FIRST_PAGE, see run.sh)
  at S move X Y            pointer to X,Y
  at S click X Y           pointer to X,Y, left button down PRESS_DELAY later, up 50 ms after that
  at S drag X0 Y0 X1 Y1 [N]   pointer to X0,Y0, press PRESS_DELAY later, move in N steps (default
                           25) 20 ms apart, release
  at S path X,Y X,Y ...    pointer to the first point, press PRESS_DELAY later, move through the others (each segment in
                           PATH_STEPS moves 20 ms apart), release: a free-hand line (RegionHolder)
  at S type TEXT           keys for TEXT, 150 ms apart (\\n Enter, \\b Backspace); {SPEC} in
                           TEXT is a script variable's value at that moment (NAME, NAME[i],
                           NAME[i].left, NAME[VAR].left …, or sums, products and integer
                           quotients of them and numbers: {A+B-1}, {A*B}, {A/B};
                           {mask:NAME} is what the last field of
                           the EditBox mask in the CString NAME expects): an answer the page
                           drew with Random, see below
  at S key VK              a virtual key (decimal or 0x…), e.g. 13 for Enter
  at S click {SPEC} {SPEC} …   any coordinate of move, click, drag or path may be {SPEC}: its value
                           at the press (S + PRESS_DELAY), e.g. {@Sprite_Holder.3.x+12}, a
                           sprite's position (@NAME.ID.x|y|v, Group.NAME for the group's; hx|hy
                           a point to press on its picture, opaque in this frame and the ones
                           next to it): to
                           catch something that moves at random (under Wine played LOOKAHEAD
                           after the values are read)
  at S when {SPEC}OPN STEP   STEP (any of these but shot, or another `when`) only if SPEC (a
                           variable or sum, as in `type`) compares so with the number N at that
                           moment (OP one of == != < <= > >=, no spaces): input that depends on
                           what the page drew with Random. The conditions of all steps at one S
                           are read together, at the first of them
  at S winekey NAME        an X key (e.g. Escape) sent to Wine only: a Windows dialog the port
                           does not have (the print dialog), so the port gets nothing
  at S close               the program is closed (Wine: Alt+F4; port: --quit), so the close page
                           (CLOSE.BDF) saves the player's data
  at S shot [mask X0 Y0 X1 Y1]   a screenshot (the rectangle left out of its comparison)
  mask X0 Y0 X1 Y1         a rectangle left out of every comparison (one per line, several allowed)
  state none|NAME|FILE.xxx the user data file to start from: none, the one scenario NAME left
                           under Wine, or a prepared one in tools/wine/scenarios (default: the
                           copy in OUT/state)
  end S                    stop

S is seconds after the page first shows. Under Wine that moment (Tv) is found by shooting the
screen every ~0.1 s from the start until it is neither the empty desktop nor one colour; in the
port (Pv) by its first frame that is not one colour. Every Wine action is logged with the time it
really ran, and the port replays it at Pv + (that time − Tv) on its virtual clock, so the
original's start-up speed and xdotool's delays do not shift the input. Each Wine shot is
compared with the port's frames within WINDOW of its time, then each region that still differs
with the frames within REGION_WINDOW (as in pagepass.py: an animation on a page just loaded starts
in a phase that depends on how fast Wine loaded it). The pointer is compared too: the original draws its cursors (SetCursor n >= 0) into
the frame like the port; only the system arrow (SetCursor -1) is missing from Wine's shots.

The original seeds rand() with time(NULL). Every Wine run traces MSVCRT's srand (relay, limited
to that function by the prefix's RelayInclude) into OUT/wine/NAME/trace.log, and its argument is
the seed the port runs with (OUT/wine/NAME/seed); without it, seeds around Wine's launch time are
tried and the closest run counts (pagepass.py). A `type` step with {SPEC} and a `when` step are
resolved during the Wine run, just before they are played: the port runs with that seed and the actions logged so far to
the step's time and prints the variable (wsm --var); the text typed is logged, so the port's
replay types the same (a `when` step not taken is not logged, so the port skips it too). User data (xxx.xxx, the CVarStorage file) is the
same for both at the start (see `state`; the default is a copy taken once in OUT/state), and the
file each side leaves at the end is compared byte for byte (OUT/wine/NAME/xxx.xxx). A Wine run
not closed by `close` is killed, like a port run cut off at its end.

Writes OUT/wine/NAME/{launch,log.txt,sNN.png}, OUT/port/NAME.txt and, for shots that differ,
OUT/port/NAME-sNN.png (the best port frame) and -diff.png.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pagepass  # noqa: E402

ROOT = pagepass.ROOT
SCN = os.path.join(ROOT, 'tools', 'wine', 'scenarios')
INSTALL = os.path.join(ROOT, 'wineprefix', 'drive_c', 'WSMatem')
STATE = ('xxx.xxx',)
SAVE = 'xxx.xxx'
WINDOW = (-1.5, 1.5)        # the whole frame
REGION_WINDOW = (-3.0, 4.0)  # a region that still differs (independent animations: pagepass.py)
STEP = 0.05
PARK = pagepass.PARK
PARK_AT = (0.8, 1.5)
DISPLAY = ':79'
DESKTOP = None  # the empty Wine desktop's colour, learnt from the first shot


COND = re.compile(r'\{([^}]+)\}(==|!=|<=|>=|<|>)(-?\d+)$')


def parse_step(t, rest):
    """(t, what, args) from what follows `at S`; None if it cannot be read."""
    w = rest.split()
    what, args = w[0], w[1:]
    if what == 'when':  # when {SPEC}OPN STEP: STEP only if the condition holds then
        m = COND.match(args[0]) if args else None
        sub = parse_step(t, rest.split(None, 2)[2]) if m and len(args) > 1 else None
        if sub is None or sub[1] == 'shot':
            return None
        return (t, 'when', [m.group(1), m.group(2), int(m.group(3)), sub])
    if what == 'type':
        args = [rest.split(None, 1)[1]]
    elif what == 'close':
        args = []
    elif what == 'winekey':  # an X key name, sent to Wine only (its dialogs)
        args = args[:1]
    elif what == 'key':
        args = [int(a, 0) for a in args]
    elif what in ('move', 'click', 'drag'):  # a coordinate may be {SPEC}: see resolve()
        args = [a if '{' in a else int(a, 0) for a in args]
    elif what == 'path':
        args = [v if '{' in v else int(v) for a in args for v in re.split(r',(?![^{]*\})', a)]
    elif what == 'shot' and args[:1] == ['mask']:
        args = [int(a) for a in args[1:5]]
    return (t, what, args)


def holds(v, op, n):
    if v == '?':  # no such variable now
        return False
    v = int(v)
    return {'==': v == n, '!=': v != n, '<=': v <= n, '>=': v >= n, '<': v < n, '>': v > n}[op]


def parse(name):
    sc = {'name': name, 'page': None, 'steps': [], 'end': None, 'mask': [], 'state': None}
    for n, line in enumerate(open(os.path.join(SCN, name + '.scn'), encoding='utf-8'), 1):
        line = line.split('#', 1)[0].strip()
        if not line:
            continue
        w = line.split()
        if w[0] == 'page':
            sc['page'] = w[1].upper()
        elif w[0] == 'state':
            sc['state'] = w[1]
        elif w[0] == 'mask':
            sc['mask'].append(tuple(int(v) for v in w[1:5]))  # several lines: several rectangles
        elif w[0] == 'end':
            sc['end'] = float(w[1])
        elif w[0] == 'at' and len(w) >= 3:
            step = parse_step(float(w[1]), line.split(None, 2)[2])
            if step is None:
                sys.exit('%s.scn:%d: cannot read: %s' % (name, n, line))
            sc['steps'].append(step)
        else:
            sys.exit('%s.scn:%d: cannot read: %s' % (name, n, line))
    if not sc['page'] or sc['end'] is None:
        sys.exit('%s.scn: needs page and end' % name)
    sc['steps'].sort(key=lambda s: s[0])
    sc['shotmask'] = {'s%02d' % i: tuple(a) for i, (t, w, a) in enumerate(sc['steps']) if w == 'shot' and a}
    return sc


def names(args):
    nl = args or sorted(f[:-4] for f in os.listdir(SCN) if f.endswith('.scn'))
    out = []

    def add(n):  # a scenario starting from another's save file runs after it
        if n in out:
            return
        st = parse(n)['state']
        if st and st != 'none' and not st.endswith('.xxx') and st in nl:
            add(st)
        out.append(n)
    for n in nl:
        add(n)
    return out


def start_state(out, sc):
    """The save file a scenario starts from: OUT/state (default), none, or the one the scenario
    named by `state NAME` left under Wine, or a prepared file (`state FILE.xxx`, in the scenarios
    directory)."""
    if sc['state'] == 'none':
        return None
    if sc['state'] and sc['state'].endswith('.xxx'):
        return os.path.join(SCN, sc['state'])
    if sc['state']:
        f = os.path.join(out, 'wine', sc['state'], SAVE)
        if not os.path.exists(f) and PREVIEWING:  # not run under Wine yet: the preview's file
            f = os.path.join(out, 'preview', '%s-%s' % (sc['state'], SAVE))
        return f
    return os.path.join(out, 'state', SAVE)


def put_state(src, dst_dir):
    dst = os.path.join(dst_dir, SAVE)
    if src and os.path.exists(src):
        shutil.copy(src, dst)
    elif os.path.exists(dst):
        os.remove(dst)


PATH_STEPS = 8
PREVIEWING = False  # preview: a `state NAME` not run under Wine yet starts from NAME's preview file
LOOKAHEAD = 0.5  # a step with {SPEC} coordinates runs this long after its values are read
# The pointer reaches the press point this long before the button goes down. With the move and the
# press sent together, Wine handles the press first and the move after it: on a BitmapHolder item
# (no button up comes back) MouseMoveIn then runs after MouseClickOnDown and sets the last cursor.
# A user's pointer is always over the item before the press, so both sides get it that way.
PRESS_DELAY = 0.3
PREVIEW_SEED = int(os.environ.get('SCN_SEED', '1'))  # preview's seed (SCN_SEED)


def drag_points(a):
    x0, y0, x1, y1 = a[:4]
    n = a[4] if len(a) > 4 else 25
    return [(x0 + (x1 - x0) * i // n, y0 + (y1 - y0) * i // n) for i in range(n + 1)]


def path_points(a):
    """The pointer positions of a `path` step: its corners, each segment in PATH_STEPS moves."""
    corners = list(zip(a[0::2], a[1::2]))
    pts = [corners[0]]
    for (x0, y0), (x1, y1) in zip(corners, corners[1:]):
        pts += [(x0 + (x1 - x0) * i // PATH_STEPS, y0 + (y1 - y0) * i // PATH_STEPS) for i in range(1, PATH_STEPS + 1)]
    return pts


KEYSYM = {'\n': 'Return', '\b': 'BackSpace', ' ': 'space', '=': 'equal', '+': 'plus', '-': 'minus',
          ':': 'colon', '.': 'period', ',': 'comma', '*': 'asterisk', '/': 'slash', '<': 'less', '>': 'greater'}


def xdo(step):
    """xdotool arguments for one step."""
    t, what, a = step
    if what == 'move':
        return ['mousemove', str(a[0]), str(a[1])]
    if what == 'click':
        return ['mousemove', str(a[0]), str(a[1]), 'sleep', str(PRESS_DELAY), 'mousedown', '1', 'sleep', '0.05',
                'mouseup', '1']
    if what in ('drag', 'path'):
        pts = drag_points(a) if what == 'drag' else path_points(a)
        cmd = ['mousemove', str(pts[0][0]), str(pts[0][1]), 'sleep', str(PRESS_DELAY), 'mousedown', '1']
        for x, y in pts[1:]:
            cmd += ['sleep', '0.02', 'mousemove', str(x), str(y)]
        return cmd + ['sleep', '0.02', 'mouseup', '1']
    if what == 'type':
        txt = a[0].replace('\\n', '\n').replace('\\b', '\b')
        cmd = []
        for ch in txt:
            key = KEYSYM.get(ch, ch)
            cmd += ['key', '--delay', '0', key, 'sleep', '0.15']
        return cmd
    if what == 'close':
        return ['key', 'alt+F4']
    if what == 'winekey':
        return ['key', a[0]]
    if what == 'key':
        return ['key', {13: 'Return', 8: 'BackSpace', 27: 'Escape', 32: 'space', 35: 'End', 36: 'Home',
                        37: 'Left', 38: 'Up', 39: 'Right', 40: 'Down', 46: 'Delete', 9: 'Tab'}.get(a[0], hex(a[0]))]
    raise ValueError(what)


def shot(path, env):
    subprocess.run(['import', '-window', 'root', '-crop', '640x480+0+0', path], env=env,
                   stderr=subprocess.DEVNULL)


def blank(path):
    from PIL import Image
    im = Image.open(path).convert('RGB').crop((0, 0, 640, 480))
    return im.getcolors(1) is not None


def wine_one(out, sc, env):
    global DESKTOP
    d = os.path.join(out, 'wine', sc['name'])
    shutil.rmtree(d, ignore_errors=True)
    os.makedirs(d)
    put_state(start_state(out, sc), INSTALL)
    pagepass.patch_prj(sc['page'])
    open(os.path.join(d, 'launch'), 'w').write('%d\n' % int(time.time()))
    trace = os.environ.get('SCN_TRACE')  # e.g. +timestamp,+dsound: more of Wine's log in trace.log
    tf = open(os.path.join(d, 'trace.log'), 'w')
    tmp = scratch(out)
    pv = port_pv(sc, tmp)  # for the {SPEC} values
    shutil.rmtree(tmp, ignore_errors=True)
    p = subprocess.Popen(['wine', 'explorer', '/desktop=wsm,640x480', 'C:\\WSMatem\\WSMatem.exe'],
                         cwd=INSTALL, env=dict(env, WINEDEBUG=','.join(x for x in (trace, '+relay') if x)),
                         stdout=subprocess.DEVNULL, stderr=tf)
    t0 = time.monotonic()
    if trace:  # the trace's timestamps are Wine's own clock: note ours beside it
        open(os.path.join(d, 'trace-t0'), 'w').write('%.3f\n' % time.time())
    log = []
    try:
        # Wine centres the pointer when its desktop opens: park it before the page is up
        parks = list(PARK_AT)
        probe = os.path.join(d, 'probe.png')
        prev = t0
        tv = None
        while time.monotonic() - t0 < 30:
            if parks and time.monotonic() - t0 >= parks[0]:
                parks.pop(0)
                subprocess.run(['xdotool', 'mousemove', str(PARK[0]), str(PARK[1])], env=env)
            a = time.monotonic()
            shot(probe, env)
            b = time.monotonic()
            if os.path.exists(probe) and not blank(probe):
                tv = (prev + (a + b) / 2) / 2  # it showed between the last blank shot and this one
                break
            prev = (a + b) / 2
        if tv is None:
            log.append('error page never showed')
            return
        log.append('tv %.3f' % (tv - t0))
        known = {}  # nominal time -> the `when` values of that moment, read once
        for i, step in enumerate(sc['steps']):
            time.sleep(max(0.0, tv + step[0] - time.monotonic()))
            a = time.monotonic()
            if step[1] == 'when' and step[0] not in known:
                ex = sorted({e for st in sc['steps'] if st[0] == step[0] for e, _, _ in conds(st)[0]})
                known = {step[0]: evaluate(out, sc, log, pv, d, a - tv, ex, strict=False)}
                a = time.monotonic()
            if step[1] == 'shot':
                shot(os.path.join(d, 's%02d.png' % i), env)
                b = time.monotonic()
                log.append('%.3f shot s%02d' % ((a + b) / 2 - tv, i))
            else:
                if has_coords(step):  # values for a moment just ahead, then played at that moment
                    at = max(step[0], a - tv + LOOKAHEAD)
                    step = resolve(out, sc, log, pv, d, at, step, known=known.get(step[0]))
                    if step is None:
                        continue
                    time.sleep(max(0.0, tv + at - time.monotonic()))
                    a = time.monotonic()
                elif step[1] == 'when' or (step[1] == 'type' and '{' in step[2][0]):
                    step = resolve(out, sc, log, pv, d, a - tv, step, known=known.get(step[0]))
                    if step is None:  # not logged: the port does not play it either
                        continue
                    a = time.monotonic()
                subprocess.run(['xdotool'] + xdo(step), env=env)
                log.append('%.3f %s %s' % (a - tv, step[1], ' '.join(str(x) for x in step[2])))
        time.sleep(max(0.0, tv + sc['end'] - time.monotonic()))
    finally:
        open(os.path.join(d, 'log.txt'), 'w').write('\n'.join(log) + '\n')
        subprocess.run(['wineserver', '-k'], env=env, stderr=subprocess.DEVNULL)
        p.wait()
        if os.path.exists(os.path.join(INSTALL, SAVE)):  # the user data file as the original left it
            shutil.copy(os.path.join(INSTALL, SAVE), os.path.join(d, SAVE))
        if os.path.exists(os.path.join(d, 'probe.png')):
            os.remove(os.path.join(d, 'probe.png'))
        tf.close()
        seed = traced_seed(d)
        if seed is not None:
            open(os.path.join(d, 'seed'), 'w').write('%d\n' % seed)


def traced_seed(d):
    """The last seed MSVCRT's srand got in the Wine run's relay trace (Call msvcrt.srand(hex))."""
    seed = None
    try:
        for line in open(os.path.join(d, 'trace.log'), errors='replace'):
            m = re.search(r'Call msvcrt\.srand\(([0-9a-fA-F]+)\)', line)
            if m:
                seed = int(m.group(1), 16)
    except OSError:
        pass
    return seed


def values(out, sc, log, pv, d, t, specs, seed=None, strict=True):
    """Script variables at the step's time t, during the Wine run: the port with the traced seed
    (or `seed`) and the actions logged so far, run to t, prints each one (wsm --var)."""
    for _ in range(50):  # the trace is written as Wine runs
        if seed is not None:
            break
        seed = traced_seed(d)
        if seed is not None:
            break
        time.sleep(0.1)
    if seed is None:
        sys.exit('%s: no srand in the trace, cannot read %s' % (sc['name'], ' '.join(specs)))
    acts = []
    for line in log[1:]:
        w = line.split()
        acts.append((float(w[0]), w[1], w[2:]))
    tmp = scratch(out)
    try:
        save = os.path.join(tmp, 'save')
        os.makedirs(save)
        put_state(start_state(out, sc), save)
        at = '%.2f' % (round((pv + t) * 100) / 100)
        args = [a for a in port_args(sc, acts, pv)]
        while '--only' in args:
            i = args.index('--only')
            del args[i:i + 3]
        cmd = [os.path.join(ROOT, 'build', 'wsm'), '--headless', os.path.join(ROOT, 'YDP_WS_MAT.iso'),
               '--out', tmp, '--save', save, '--goto', sc['page'], '--seed', str(seed), '--until', at,
               '--every', '1000', '--rest', str(PARK[0]), str(PARK[1])] + args
        for sp in specs:
            cmd += ['--var', at, sp]
        r = subprocess.run(cmd, capture_output=True, text=True, encoding='cp1250', errors='replace', timeout=600)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    val = {}
    for line in r.stdout.splitlines():
        w = line.split(' ', 3)  # var TIME SPEC VALUE (a CString value may hold spaces)
        if len(w) == 4 and w[0] == 'var':
            val[w[2]] = w[3]
    for sp in specs:
        if val.get(sp, '?') == '?':
            if strict:
                sys.exit('%s: no value for {%s} at %.2f' % (sc['name'], sp, t))
            val[sp] = '?'  # a condition on it is false (e.g. the page has changed)
    return val


TERM = re.compile(r'\s*([+-]?)\s*([^+\s-][^+-]*?)\s*(?=[+-]|$)')


def terms(expr):
    """[(sign, [factor, ...])] of `A*B+C/2-3`: products and integer quotients of variables and
    numbers, added and subtracted; a factor after / is kept as '/NAME'."""
    out = []
    for m in TERM.finditer(expr):
        fs = re.split(r'(?=[*/])', m.group(2))
        out.append((-1 if m.group(1) == '-' else 1,
                    [f.strip().lstrip('*').strip() if not f.strip().startswith('/') else '/' + f.strip()[1:].strip()
                     for f in fs if f.strip()]))
    return out


def evaluate(out, sc, log, pv, d, t, exprs, seed=None, strict=True):
    """{expr: value} of SPECs at t (values()); an expr may add, subtract and multiply variables
    and numbers ({NAME[i].left+NAME[i].top}, {A*B}, {@Sprite_Holder.3.x+10}); a lone variable
    may be text."""
    num = re.compile(r'\d+$')
    masks = [e for e in exprs if e.startswith('mask:')]
    exprs = [e for e in exprs if not e.startswith('mask:')]
    names = sorted({f.lstrip('/') for e in exprs for _, fs in terms(e) for f in fs if not num.match(f.lstrip('/'))} |
                   {e[5:] for e in masks})
    val = values(out, sc, log, pv, d, t, names, seed, strict) if names else {}
    res = {}
    for e in masks:  # mask:NAME, an EditBox mask in a CString: the text its last field expects
        m = re.findall(r'\[0/l\d+ ([^\]]*)\]', val[e[5:]])
        if not m:
            sys.exit('%s: {%s}: no field in %r' % (sc['name'], e, val[e[5:]]))
        res[e] = m[-1]
    for e in exprs:
        tl = terms(e)
        if len(tl) == 1 and tl[0][0] == 1 and len(tl[0][1]) == 1 and not num.match(tl[0][1][0]) \
                and not tl[0][1][0].startswith('/'):
            res[e] = val[tl[0][1][0]]
            continue
        if any(val.get(f.lstrip('/')) == '?' for _, fs in tl for f in fs):
            res[e] = '?'
            continue
        total = 0
        for sg, fs in tl:
            prod = 1
            for f in fs:
                v = int(f.lstrip('/')) if num.match(f.lstrip('/')) else int(val[f.lstrip('/')])
                prod = prod // v if f.startswith('/') else prod * v  # the script's int division (both positive)
            total += sg * prod
        res[e] = str(total)
    return res


def fill(out, sc, log, pv, d, t, text, seed=None):
    """A `type` step's {SPEC}s replaced by their values at t (evaluate())."""
    exprs = re.findall(r'\{([^}]+)\}', text)
    val = evaluate(out, sc, log, pv, d, t, exprs, seed)
    for e in exprs:
        text = text.replace('{%s}' % e, val[e])
    return text


def conds(step):
    """[(expr, op, n)] of a step's `when` conditions (nested ones too) and its own step."""
    c = []
    while step[1] == 'when':
        c.append(tuple(step[2][:3]))
        step = step[2][3]
    return c, step


def has_coords(step):
    """Does the step (or a `when` step's own step) have a {SPEC} coordinate?"""
    step = conds(step)[1]
    return step[1] in ('move', 'click', 'drag', 'path') and any(isinstance(a, str) for a in step[2])


def resolve(out, sc, log, pv, d, t, step, seed=None, known=None):
    """The step to play at t: a `when` step's own step if its conditions hold (else None; their
    values from `known` when given: read once for the steps of one moment), a `type` step's text
    with its {SPEC}s filled, {SPEC} coordinates with the values at the press (t + PRESS_DELAY; a
    move's at t): where a moving sprite will be then."""
    c, step = conds(step)
    if c:
        val = known if known is not None else evaluate(out, sc, log, pv, d, t, [e for e, _, _ in c], seed, strict=False)
        if not all(holds(val[e], op, n) for e, op, n in c):
            return None
    if step[1] == 'type' and '{' in step[2][0]:
        step = (step[0], 'type', [fill(out, sc, log, pv, d, t, step[2][0], seed)])
    if has_coords(step):
        ex = [a[1:-1] for a in step[2] if isinstance(a, str)]
        val = evaluate(out, sc, log, pv, d, t + (0 if step[1] == 'move' else PRESS_DELAY), ex, seed)
        step = (step[0], step[1], [int(val[a[1:-1]]) if isinstance(a, str) else a for a in step[2]])
    return (t,) + step[1:]  # played at t


def wine(out, nlist):
    env = dict(os.environ, WINEPREFIX=os.path.join(ROOT, 'wineprefix'), WINEDEBUG='-all',
               WINEDLLOVERRIDES='mscoree,mshtml=', DISPLAY=DISPLAY)
    # +relay traces only MSVCRT's srand (the seed) and rand (who draws, and what); RelayInclude is read when +relay is on
    subprocess.run(['wine', 'reg', 'add', 'HKCU\\Software\\Wine\\Debug', '/v', 'RelayInclude', '/d',
                    'msvcrt.srand;msvcrt.rand', '/f'], env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    subprocess.run(['wineserver', '-w'], env=env)
    st = os.path.join(out, 'state')
    if not os.path.isdir(st):
        os.makedirs(st)
        for f in STATE:
            if os.path.exists(os.path.join(INSTALL, f)):
                shutil.copy(os.path.join(INSTALL, f), os.path.join(st, f))
    saved = {f: open(os.path.join(INSTALL, f), 'rb').read() for f in STATE if os.path.exists(os.path.join(INSTALL, f))}
    x = subprocess.Popen(['Xvfb', DISPLAY, '-screen', '0', '800x600x24', '-nolisten', 'tcp'],
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    time.sleep(1)
    try:
        for n in nlist:
            wine_one(out, parse(n), env)
            print(n, open(os.path.join(out, 'wine', n, 'log.txt')).readline().strip(), flush=True)
    finally:
        pagepass.restore_prj()
        for f in STATE:
            if f in saved:
                open(os.path.join(INSTALL, f), 'wb').write(saved[f])
            elif os.path.exists(os.path.join(INSTALL, f)):
                os.remove(os.path.join(INSTALL, f))
        x.kill()


def read_log(out, name):
    """Wine's log: tv, then (time after Tv, step) for every action and shot as it really ran."""
    acts = []
    tv = None
    for line in open(os.path.join(out, 'wine', name, 'log.txt')):
        w = line.split()
        if not w:
            continue
        if w[0] == 'tv':
            tv = float(w[1])
        elif w[0] == 'error':
            return None, []
        else:
            acts.append((float(w[0]), w[1], w[2:]))
    return tv, acts


def port_args(sc, acts, pv):
    """The port's command line for the Wine log's actions, at Pv + their real times."""
    def at(s):
        return '%.2f' % (round((pv + s) * 100) / 100)

    args = []
    win = []
    for (s, what, a) in acts:
        if what == 'shot':
            win += ['--only', '%.2f' % max(0, pv + s + REGION_WINDOW[0]), '%.2f' % (pv + s + REGION_WINDOW[1])]
        elif what == 'move':
            args += ['--move', at(s)] + a
        elif what == 'click':
            args += ['--move', at(s)] + a + ['--click', at(s + PRESS_DELAY)] + a
        elif what in ('drag', 'path'):
            v = [int(x) for x in a]
            pts = drag_points(v) if what == 'drag' else path_points(v)
            args += ['--move', at(s), str(pts[0][0]), str(pts[0][1]),
                     '--drag', at(s + PRESS_DELAY), ' '.join('%d,%d' % p for p in pts)]
        elif what == 'type':
            args += ['--type', at(s), ' '.join(a)]
        elif what == 'key':
            args += ['--key', at(s), a[0]]
        elif what == 'close':
            args += ['--quit', at(s)]
    return args + win


def scratch(out):
    """A temporary directory for a port run's frames, under OUT (on disk: a run with the region
    windows writes up to a few GB of BMPs, too much for a RAM-backed /tmp)."""
    os.makedirs(os.path.join(out, 'tmp'), exist_ok=True)
    return tempfile.mkdtemp(dir=os.path.join(out, 'tmp'))


def port_pv(sc, tmp):
    """The port's Pv: its first frame (10 ms steps) that is not one colour."""
    from PIL import Image
    d = os.path.join(tmp, 'pv')
    os.makedirs(os.path.join(d, 'save'))
    subprocess.run([os.path.join(ROOT, 'build', 'wsm'), '--headless', os.path.join(ROOT, 'YDP_WS_MAT.iso'),
                    '--out', d, '--save', os.path.join(d, 'save'), '--goto', sc['page'], '--until', '5',
                    '--every', '0.01', '--rest', str(PARK[0]), str(PARK[1])],
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=600)
    for f in sorted(os.listdir(d)):
        if f.startswith('t-') and f.endswith('ms.bmp') and Image.open(os.path.join(d, f)).convert('RGB').getcolors(1) is None:
            return int(f[2:-6]) / 1000
    return 0.0


def run_port(out, sc, acts, pv, seed):
    from PIL import Image, ImageChops
    wd = os.path.join(out, 'wine', sc['name'])
    tmp = scratch(out)
    try:
        save = os.path.join(tmp, 'save')
        os.makedirs(save)
        put_state(start_state(out, sc), save)
        cmd = [os.path.join(ROOT, 'build', 'wsm'), '--headless', os.path.join(ROOT, 'YDP_WS_MAT.iso'),
               '--out', tmp, '--save', save, '--goto', sc['page'], '--seed', str(seed),
               '--until', '%.2f' % (pv + sc['end'] + 2), '--every', str(STEP),
               '--rest', str(PARK[0]), str(PARK[1])] + port_args(sc, acts, pv)
        r = subprocess.run(cmd, capture_output=True, text=True, timeout=1200)
        pages = {}
        for line in r.stdout.splitlines():
            w = line.split()
            if len(w) == 2 and w[0].endswith('s'):
                pages[int(round(float(w[0][:-1]) * 1000))] = w[1]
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
        for (s, what, a) in acts:
            if what != 'shot':
                continue
            sid = a[0]
            b = Image.open(os.path.join(wd, sid + '.png')).convert('RGB').crop((0, 0, 640, 480))
            mask = sc['mask']
            extra = sc['shotmask'].get(sid)
            c = (pv + s) * 1000
            near = sorted((ms for ms in frames if c + WINDOW[0] * 1000 <= ms <= c + WINDOW[1] * 1000),
                          key=lambda ms: abs(ms - c))
            wide = sorted((ms for ms in frames if c + REGION_WINDOW[0] * 1000 <= ms <= c + REGION_WINDOW[1] * 1000),
                          key=lambda ms: abs(ms - c))
            best = None
            for ms in near:
                dd = ImageChops.difference(frame(ms), b).convert('L')
                [dd.paste(0, m) for m in mask]
                if extra:
                    dd.paste(0, extra)
                n = 640 * 480 - dd.histogram()[0]
                if best is None or n < best[0]:
                    best = (n, ms, dd)
                if n == 0:
                    break
            if best is None:
                res.append((sid, s, None))
                continue
            whole, ms, dd = best
            parts = dd.copy()
            if whole:
                for rr in pagepass.regions(dd):
                    wr = b.crop(rr)
                    rbest = None
                    for m2 in wide:
                        d2 = ImageChops.difference(frame(m2).crop(rr), wr).convert('L')
                        k = d2.size[0] * d2.size[1] - d2.histogram()[0]
                        if rbest is None or k < rbest[0]:
                            rbest = (k, d2)
                        if k == 0:
                            break
                    parts.paste(rbest[1], rr[:2])
                [parts.paste(0, m) for m in mask]
                if extra:
                    parts.paste(0, extra)
            n = 640 * 480 - parts.histogram()[0]
            page = pages.get(ms) or pages.get(ms - ms % 50, '?')
            res.append((sid, s, (n, ms, parts.getbbox(), frame(ms), parts, whole, page)))
        sf = os.path.join(save, SAVE)
        return res, open(sf, 'rb').read() if os.path.exists(sf) else None
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def port_one(args):
    out, name = args
    sc = parse(name)
    tv, acts = read_log(out, name)
    if tv is None:
        open(os.path.join(out, 'port', name + '.txt'), 'w').write('error Wine run failed\n')
        return name + ' Wine run failed'
    tmp = scratch(out)
    try:
        pv = port_pv(sc, tmp)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    l0 = int(open(os.path.join(out, 'wine', name, 'launch')).read())
    best = None
    sf = os.path.join(out, 'wine', name, 'seed')
    seeds = [int(open(sf).read())] if os.path.exists(sf) else [l0 + 1, l0 + 2, l0, l0 + 3, l0 + 4]
    for seed in seeds:
        res, saved = run_port(out, sc, acts, pv, seed)
        total = sum(r[2][0] if r[2] else 10 ** 9 for r in res)
        if best is None or total < best[0]:
            best = (total, seed, res, saved)
        if total == 0:
            break
    total, seed, res, saved = best
    wf = os.path.join(out, 'wine', name, SAVE)
    wsaved = open(wf, 'rb').read() if os.path.exists(wf) else None
    if saved == wsaved:
        save_line = 'save same (%s)' % ('%d bytes' % len(saved) if saved is not None else 'no file')
    else:
        save_line = 'save DIFFERENT (port %s, Wine %s)' % (len(saved) if saved is not None else 'none',
                                                         len(wsaved) if wsaved is not None else 'none')
        if saved is not None:
            open(os.path.join(out, 'port', name + '-' + SAVE), 'wb').write(saved)
    lines = ['seed %d (launch %+d) tv %.3f pv %.3f' % (seed, seed - l0, tv, pv)]
    for sid, s, b in res:
        if b is None:
            lines.append('%s %7.3f no-frames' % (sid, s))
            continue
        n, ms, bbox, a, dd, whole, page = b
        lines.append('%s %7.3f %6d ms %7d px bbox %s (one frame: %d px) %s' % (sid, s, ms, n, bbox, whole, page))
        if n:
            a.save(os.path.join(out, 'port', '%s-%s.png' % (name, sid)))
            dd.point(lambda v: 255 if v else 0).save(os.path.join(out, 'port', '%s-%s-diff.png' % (name, sid)))
    lines.append(save_line)
    open(os.path.join(out, 'port', name + '.txt'), 'w').write('\n'.join(lines) + '\n')
    return name + ' ' + ' '.join(l.split()[4] if ' px ' in l else '-' for l in lines[1:-1]) + ' ' + save_line


def preview(out, name):
    """The port alone, at the scenario's own times: OUT/preview/NAME-sNN.png (for writing scenarios)."""
    global PREVIEWING
    PREVIEWING = True
    sc = parse(name)
    d = os.path.join(out, 'preview')
    os.makedirs(d, exist_ok=True)
    tmp = scratch(out)
    try:
        pv = port_pv(sc, tmp)
        acts, log = [], ['tv 0']  # {SPEC}s filled from the port with seed PREVIEW_SEED
        known = {}  # the `when` values of one moment, read once (as under Wine)
        for i, step in enumerate(sc['steps']):
            if step[1] == 'when' and step[0] not in known:
                ex = sorted({e for st in sc['steps'] if st[0] == step[0] for e, _, _ in conds(st)[0]})
                known = {step[0]: evaluate(out, sc, log, pv, d, step[0], ex, PREVIEW_SEED, strict=False)}
            k = known.get(step[0])
            if has_coords(step):  # played LOOKAHEAD late, as under Wine
                step = (step[0] + LOOKAHEAD,) + step[1:]
            if step[1] == 'when' or has_coords(step) or (step[1] == 'type' and '{' in step[2][0]):
                step = resolve(out, sc, log, pv, d, step[0], step, seed=PREVIEW_SEED, known=k)
                if step is None:
                    continue
            t, what, a = step
            a = ['s%02d' % i] if what == 'shot' else [str(v) for v in a]
            acts.append((t, what, a))
            if what != 'shot':
                log.append('%.3f %s %s' % (t, what, ' '.join(a)))
        save = os.path.join(tmp, 'save')
        os.makedirs(save)
        src = start_state(out, sc)
        if sc['state'] and sc['state'] != 'none' and not os.path.exists(src):  # not run under Wine yet
            src = os.path.join(d, '%s-%s' % (sc['state'], SAVE))
        put_state(src, save)
        args = [a for a in port_args(sc, acts, pv)]
        while '--only' in args:  # one frame per shot
            i = args.index('--only')
            del args[i:i + 3]
        shots = ['%.2f' % (round((pv + t) * 20) / 20) for t, w, _ in acts if w == 'shot']
        for t in shots:
            args += ['--only', t, t]
            for sp in os.environ.get('SCN_VARS', '').split():  # e.g. SCN_VARS='graj pozostalo'
                args += ['--var', t, sp]
        r = subprocess.run([os.path.join(ROOT, 'build', 'wsm'), '--headless', os.path.join(ROOT, 'YDP_WS_MAT.iso'),
                            '--out', tmp, '--save', save, '--goto', sc['page'], '--seed', str(PREVIEW_SEED),
                            '--until', '%.2f' % (pv + sc['end']),
                            '--every', str(STEP), '--rest', str(PARK[0]), str(PARK[1])] + args,
                           capture_output=True, text=True, encoding='cp1250', errors='replace', timeout=1200)
        print(r.stdout, end='')
        if os.environ.get('WSM_TRACE_EVENTS'):  # the port's event trace (stderr)
            print(r.stderr, end='')
        if os.path.exists(os.path.join(save, SAVE)):
            shutil.copy(os.path.join(save, SAVE), os.path.join(d, name + '-' + SAVE))
        for (t, w, a), ts in zip([x for x in acts if x[1] == 'shot'], shots):
            f = os.path.join(tmp, 't-%06dms.bmp' % round(float(ts) * 1000))
            if os.path.exists(f):
                shutil.copy(f, os.path.join(d, '%s-%s.bmp' % (name, a[0])))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)


def port(out, nlist):
    import multiprocessing
    os.makedirs(os.path.join(out, 'port'), exist_ok=True)
    todo = [(out, n) for n in nlist if os.path.exists(os.path.join(out, 'wine', n, 'log.txt'))]
    with multiprocessing.Pool(max(1, min(len(todo), 4))) as pool:
        for line in pool.imap_unordered(port_one, todo):
            print(line, flush=True)


def report(out):
    rows = []
    for f in sorted(os.listdir(os.path.join(out, 'port'))):
        if not f.endswith('.txt'):
            continue
        px = []
        save = '-'
        for line in open(os.path.join(out, 'port', f)):
            w = line.split()
            if w[0] == 'save':
                save = w[1]
                continue
            if w[0] in ('seed', 'error'):
                if w[0] == 'error':
                    px.append(-1)
                continue
            px.append(int(w[4]) if len(w) > 5 and w[5] == 'px' else -1)
        rows.append((f[:-4], px, save))
    for name, px, save in rows:
        print('%-24s save %-9s %s' % (name, save, ' '.join('%6d' % p for p in px)))
    ok = sum(1 for _, px, save in rows if px and max(px) == 0 and min(px) == 0 and save == 'same')
    print('%d scenarios: %d identical at every shot and in the user data file' % (len(rows), ok))


def main():
    if len(sys.argv) < 3 or sys.argv[1] not in ('wine', 'port', 'report', 'preview'):
        sys.exit(__doc__)
    out = os.path.abspath(sys.argv[2])
    if sys.argv[1] == 'wine':
        wine(out, names(sys.argv[3:]))
    elif sys.argv[1] == 'port':
        port(out, names(sys.argv[3:]))
    elif sys.argv[1] == 'preview':
        for n in names(sys.argv[3:]):
            preview(out, n)
    else:
        report(out)


if __name__ == '__main__':
    main()
