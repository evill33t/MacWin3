#!/usr/bin/env python3
"""Starts every test program headless, takes a screenshot, asks it to quit and reports what happened.

  tests/smoke.py [--bin build/macwin3] [--out DIR] [--jobs N] [NAME...]

Programs come from local/apps (not part of the project). Each run gets a fresh drive C:, so runs are
independent and can go in parallel. Exit status 1 when a program crashed, hung or failed to start.
"""
import argparse, concurrent.futures as cf, os, re, shutil, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# name: (program, arguments)
APPS = {
    'TASKMAN': 'TASKMAN/TASKMAN.EXE', 'CLOCK': 'CLOCK/CLOCK.EXE', 'CALC': 'CALC/CALC.EXE',
    'WINMINE': 'WINMINE/WINMINE.EXE', 'SYSEDIT': 'SYSEDIT/SYSEDIT.EXE', 'SOL': 'SOL/SOL.EXE',
    'CHARMAP': 'CHARMAP/CHARMAP.EXE', 'NOTEPAD': 'NOTEPAD/NOTEPAD.EXE', 'CLIPBRD': 'CLIPBRD/CLIPBRD.EXE',
    'RECORDER': 'RECORDER/RECORDER.EXE', 'CALENDAR': 'CALENDAR/CALENDAR.EXE', 'TERMINAL': 'TERMINAL/TERMINAL.EXE',
    'PROGMAN': 'PROGMAN/PROGMAN.EXE', 'PACKAGER': 'PACKAGER/PACKAGER.EXE', 'CARDFILE': 'CARDFILE/CARDFILE.EXE',
    'WINFILE': 'WINFILE/WINFILE.EXE', 'WRITE': 'WRITE/WRITE.EXE', 'PBRUSH': 'PBRUSH/PBRUSH.EXE',
    'CONTROL': 'CONTROL/CONTROL.EXE', 'SOUNDREC': 'SOUNDREC/SOUNDREC.EXE', 'MPLAYER': 'MPLAYER/MPLAYER.EXE',
    'WINHELP': 'WINHELP/WINHELP.EXE', 'PRINTMAN': 'PRINTMAN/PRINTMAN.EXE', 'WINVER': 'WINVER/WINVER.EXE',
    'WINTUTOR': 'WINTUTOR/WINTUTOR.EXE', 'DRWATSON': 'DRWATSON/DRWATSON.EXE', 'DBWIN': 'DBWIN/DBWIN.EXE',
    'SHED': 'SHED/SHED.EXE', 'WPS': 'WPS/WPS.EXE', 'BMPREFW': 'BMPREFW/BMPREFW.EXE', 'REFQHW': 'REFQHW/REFQHW.EXE',
    'NWPOPUP': 'NWPOPUP/NWPOPUP.EXE', 'WATT': 'WATT/WATTDRVR.EXE',
}
# Files a program expects to find: name -> [(source below local/apps, directory in the run folder)]
EXTRA = {
    'CONTROL': [('CONTROL/%s.CPL' % c, 'c/WINDOWS/SYSTEM') for c in ('MAIN', 'SND', 'DRIVERS')],
    'REFQHW': [('BMPREFW/MSTAGW.DLL', 'app')],
}
RESIDENT = {'NWPOPUP'}      # a background helper without a window: it has nothing that could be closed
SCRIPT = 'idle 300 6000\nwindows\nmenus\nscreenshot {shot}\nquit\nexpect-exit 4000\n'


def run(name, rel, a):
    exe = os.path.join(ROOT, 'local/apps', rel)
    work = os.path.join(a.out, name)
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    if not os.path.exists(exe):
        return name, 'MISSING', 0, []
    prog = os.path.join(work, 'app')          # programs write beside themselves: never touch the originals
    shutil.copytree(os.path.dirname(exe), prog)
    for src, sub in EXTRA.get(name, []):
        os.makedirs(os.path.join(work, sub), exist_ok=True)
        shutil.copy(os.path.join(ROOT, 'local/apps', src), os.path.join(work, sub))
    script = os.path.join(work, 'script.txt')
    text = SCRIPT.format(shot=os.path.join(a.out, name + '.png'))
    open(script, 'w').write(text.replace('quit\nexpect-exit 4000', 'kill') if name in RESIDENT else text)
    env = dict(os.environ, MACWIN3_NOSOUND='1')
    t = time.time()
    log = os.path.join(work, 'log.txt')
    with open(log, 'w') as f:
        p = subprocess.Popen([a.bin, '--container', os.path.join(work, 'c'), '--script', script,
                              os.path.join(prog, os.path.basename(exe))], stdout=f, stderr=subprocess.STDOUT, env=env)
        try:
            code = p.wait(a.timeout)
        except subprocess.TimeoutExpired:
            p.kill(); p.wait(); code = 'HANG'
    out = open(log, errors='replace').read()
    # The exit code is the program's own, and some programs return 1: the log tells whether it started.
    started = 'WINDOWS BEGIN' in out and 'Cannot Start Program' not in out
    status = 'HANG' if code == 'HANG' else 'CRASH' if code == 4 or '! fault' in out else 'NOSTART' if not started \
        else 'SCRIPT' if code == 2 and name not in RESIDENT else 'ok'
    notes = sorted(set(re.findall(r'unimplemented (\S+ \S+)', out)))
    notes += [l for l in out.splitlines() if re.search(r'MSGBOX|fault|crash|FAIL|missing import|unresolved|timed out', l, re.I)][:4]
    return name, status, time.time() - t, notes


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--bin', default=os.path.join(ROOT, 'build/macwin3'))
    ap.add_argument('--out', default=os.path.join(ROOT, 'local/smoke'))
    ap.add_argument('--jobs', type=int, default=6)
    ap.add_argument('--timeout', type=float, default=20)
    ap.add_argument('names', nargs='*')
    a = ap.parse_args()
    a.out, a.bin = os.path.abspath(a.out), os.path.abspath(a.bin)
    names = [n.upper() for n in a.names] or list(APPS)
    bad = 0
    with cf.ThreadPoolExecutor(a.jobs) as ex:
        for name, status, secs, notes in ex.map(lambda n: run(n, APPS[n], a), names):
            bad += status not in ('ok',)
            print('%-9s %-8s %4.1fs %s' % (name, status, secs, ' | '.join(x[:150] for x in notes)), flush=True)
    print('%d of %d fine' % (len(names) - bad, len(names)))
    return bad != 0


if __name__ == '__main__':
    sys.exit(main())
