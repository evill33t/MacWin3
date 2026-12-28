#!/usr/bin/env python3
"""Runs the scripts in tests/mac through the real AppKit code with invisible windows (--mac-selftest DIR --script).

  tests/run_mac.py [--bin build/macwin3] [--out DIR] [--jobs N] [-v] [NAME...]

The first line of a script names the program below local/apps: "# app: NOTEPAD [arguments]" or "# app: FOLDER/FILE.EXE". Further lines may
follow: "# restart" quits and starts the program anew with the rest of the script, "# options: ..." adds options for macwin3, "# file: PATH text" creates a file first (\\n = new line),
"# expect-file: PATH text" looks for the text in a file afterwards. Every script gets a copy of the program and a fresh drive C:.
{APP} is the copied program folder, {OUT} the folder for results. Exit status 1 when a script failed.
"""
import argparse, concurrent.futures as cf, glob, os, re, shlex, shutil, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def run(path, a):
    name = os.path.splitext(os.path.basename(path))[0]
    text = open(path, encoding='utf-8').read()
    app = shlex.split(re.search(r'^# app:\s*(.+)$', text, re.M).group(1))
    options = re.search(r'^# options:\s*(.+)$', text, re.M)
    work = os.path.join(a.out, name)
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    folder, _, exe = app[0].partition('/')
    source = os.path.join(ROOT, 'local/apps', folder)
    if not os.path.isdir(source):
        return name, 'MISSING', 0, ''
    prog, res = os.path.join(work, 'app'), os.path.join(work, 'out')
    shutil.copytree(source, prog)
    os.makedirs(res)

    def fill(s):
        return s.replace('{OUT}', res).replace('{APP}', prog)
    for name_, content in re.findall(r'^# file:\s*(\S+) ?(.*)$', text, re.M):
        open(fill(name_), 'w', encoding='cp1252', newline='').write(content.replace('\\n', '\r\n'))
    exe = exe or next(f for f in sorted(os.listdir(prog)) if f.upper() == folder + '.EXE')
    cmd = [a.bin, '--container', os.path.join(work, 'c'), '--mac-selftest', res]
    cmd += [fill(o) for o in shlex.split(options.group(1))] if options else []
    cmd += [os.path.join(prog, exe)] + [fill(x) for x in app[1:]]
    t = time.time()
    code, out = 0, ''
    for n, part in enumerate(re.split(r'^# restart$', fill(text), flags=re.M)):
        script = os.path.join(work, 'script%d.txt' % (n + 1))
        open(script, 'w', encoding='utf-8').write(part)
        try:
            p = subprocess.run(cmd[:5] + ['--script', script] + cmd[5:], stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               timeout=a.timeout, env=dict(os.environ, MACWIN3_NOSOUND='1'))
            code, out = code or p.returncode, out + p.stdout.decode('utf-8', 'replace')
        except subprocess.TimeoutExpired as e:
            code, out = 'HANG', out + (e.stdout or b'').decode('utf-8', 'replace')
            break
    for name_, want in re.findall(r'^# expect-file:\s*(\S+) (.*)$', text, re.M):
        found = os.path.exists(fill(name_)) and open(fill(name_), encoding='cp1252').read()
        if want not in (found or ''):
            code, out = code or 1, out + 'FAIL %s does not contain: %s\n' % (name_, want)
    open(os.path.join(work, 'log.txt'), 'w', encoding='utf-8').write(out)
    status = 'ok' if code == 0 and '! fault' not in out else 'HANG' if code == 'HANG' else 'FAILED'
    return name, status, time.time() - t, out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--bin', default=os.path.join(ROOT, 'build/macwin3'))
    ap.add_argument('--out', default=os.path.join(ROOT, 'local/mac'))
    ap.add_argument('--jobs', type=int, default=4)
    ap.add_argument('--timeout', type=float, default=60)
    ap.add_argument('-v', action='store_true', help='print the whole output')
    ap.add_argument('names', nargs='*')
    a = ap.parse_args()
    a.out, a.bin = os.path.abspath(a.out), os.path.abspath(a.bin)
    files = [os.path.join(ROOT, 'tests/mac', n + '.txt') for n in a.names] or sorted(glob.glob(os.path.join(ROOT, 'tests/mac/*.txt')))
    bad = 0
    with cf.ThreadPoolExecutor(a.jobs) as ex:
        for name, status, secs, out in ex.map(lambda f: run(f, a), files):
            bad += status != 'ok'
            print('%-22s %-7s %5.1fs' % (name, status, secs), flush=True)
            lines = out.splitlines()
            for l in lines if a.v else [x for x in lines if x.startswith('FAIL') or '! fault' in x][:12] if status != 'ok' else []:
                print('    ' + l)
    print('%d of %d fine' % (len(files) - bad, len(files)))
    return bad != 0


if __name__ == '__main__':
    sys.exit(main())
