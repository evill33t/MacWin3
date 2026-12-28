#!/usr/bin/env python3
"""Runs the scenario scripts of tests/scripts in parallel and reports which ones fail.

  tests/run_scripts.py [--bin build/macwin3] [--out DIR] [--jobs N] [--timeout S] [-v] [NAME or PATH...]

A NAME selects scripts by a part of the file name ("notepad", "sol_drag"). Every script gets a fresh drive C: and
a fresh copy of the program's folder, so scripts are independent of each other and never write into local/apps.

A script consists of commands as described in docs/USAGE.md, "Scripted tests". In its head, comment lines with
these words mean something:

  # app: NAME [arguments]       program: a folder of local/apps (NOTEPAD), or a file in one (CONTROL/MAIN.CPL).
                                Quotes keep an argument with spaces together. Required, usually the first line
  # options: --scale 1 ...      more options for macwin3
  # exit: N                     the exit code to expect instead of 0 (programs may return anything), or "any"; 4 is a crash
  # timeout: S                  seconds before the run counts as hung (default 30)
  # copy: SOURCE [TARGET]       copies a file or folder first. SOURCE is relative to local/apps, or to
                                tests/scripts when it begins with "./"; TARGET is a folder, default {APP}
  # file: PATH                  the lines "# | text" that follow become the contents of this file (CR LF)
  # link: PATH TARGET           makes a symbolic link
  # env: NAME=VALUE             one more environment variable
  # expect-file: PATH TEXT      after the run, the file must exist and contain TEXT (which may be missing)
  # reject-file: PATH           after the run, the file or folder must be gone
  # expect-output: TEXT         after the run, the output must contain TEXT
  # reject-output: TEXT         after the run, the output must not contain TEXT

These words are replaced everywhere: {OUT} the run's folder for output, {APP} the program folder's copy, {C} drive C:.
Screenshots with relative names go to {OUT}. A run passes when the exit code is right, nothing crashed and all
expectations hold. Exit status: 0 when every script passed.
"""
import argparse, concurrent.futures as cf, os, shlex, shutil, signal, subprocess, sys, time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, 'tests'))
import smoke

APPS = os.path.join(ROOT, 'local/apps')
SCRIPTS = os.path.join(ROOT, 'tests/scripts')
WORDS = ('app', 'options', 'exit', 'timeout', 'copy', 'file', 'link', 'env', 'expect-file', 'reject-file', 'expect-output', 'reject-output')


class BadScript(Exception):
    pass


def parseHead(text):
    """The directives of a script as {word: [values]}; "file" values are (path, contents)."""
    head, current = {}, None
    for line in text.splitlines():
        line = line.strip()
        if not line.startswith('#'):
            continue
        body = line[1:].strip()
        if current is not None and body.startswith('|'):
            current.append(body[1:][1:] if body[1:2] == ' ' else body[1:])
            continue
        current = None
        word, colon, value = body.partition(':')
        if not colon or word not in WORDS:
            continue
        value = value.strip()
        if word == 'file':
            current = []
            head.setdefault(word, []).append((value, current))
        else:
            head.setdefault(word, []).append(value)
    return head


def findProgram(name):
    if '/' in name:
        rel = name
    elif name.upper() in smoke.APPS:
        rel = smoke.APPS[name.upper()]
    else:
        rel = '%s/%s.EXE' % (name.upper(), name.upper())
    path = os.path.join(APPS, rel)
    if not os.path.exists(path):
        raise BadScript('no program local/apps/%s' % rel)
    return path


def prepare(path, text, work):
    head = parseHead(text)
    if len(head.get('app', [])) != 1:
        raise BadScript('needs one line "# app: NAME [arguments]"')
    app, out, drive = os.path.join(work, 'app'), os.path.join(work, 'out'), os.path.join(work, 'c')

    def fill(s):
        return s.replace('{OUT}', out).replace('{APP}', app).replace('{C}', drive)

    words = shlex.split(fill(head['app'][0]))
    exe = findProgram(words[0])
    shutil.copytree(os.path.dirname(exe), app)
    os.makedirs(out)
    os.makedirs(os.path.join(drive, 'WINDOWS/SYSTEM'))
    # Helpers that smoke.py gives a program are there for a script, too.
    for source, sub in smoke.EXTRA.get(words[0].split('/')[0].upper(), []):
        os.makedirs(os.path.join(work, sub), exist_ok=True)
        shutil.copy(os.path.join(APPS, source), os.path.join(work, sub))
    for value in head.get('copy', []):
        parts = shlex.split(value)
        source = os.path.join(SCRIPTS if parts[0].startswith('./') else APPS, parts[0])
        target = fill(parts[1]) if len(parts) > 1 else app
        if not os.path.exists(source):
            raise BadScript('no file %s' % parts[0])
        os.makedirs(target, exist_ok=True)
        if os.path.isdir(source):
            shutil.copytree(source, target, dirs_exist_ok=True)
        else:
            shutil.copy(source, target)
    for name, lines in head.get('file', []):
        name = fill(name)
        os.makedirs(os.path.dirname(name), exist_ok=True)
        with open(name, 'wb') as f:
            f.write(''.join(l + '\r\n' for l in lines).encode('cp1252'))
    for value in head.get('link', []):
        name, target = shlex.split(fill(value))
        os.makedirs(os.path.dirname(name), exist_ok=True)
        os.symlink(target, name)
    script = os.path.join(work, 'script.txt')
    with open(script, 'w') as f:
        f.write(fill(text))
    options = [fill(o) for v in head.get('options', []) for o in shlex.split(v)]
    command = ['--container', drive, '--screenshot-dir', out, '--script', script] + options + \
        [os.path.join(app, os.path.basename(exe))] + words[1:]
    env = dict(os.environ, MACWIN3_NOSOUND='1')
    env.update(fill(v).split('=', 1) for v in head.get('env', []))
    return head, command, env, fill


def judge(head, code, output, fill):
    """The reasons why a run failed; empty when it passed."""
    wrong = []
    want = head.get('exit', ['0'])[-1]
    failed = [l for l in output.splitlines() if l.startswith('FAIL')]
    if code == 'HANG':
        wrong.append('timed out')
    elif (code == 4 or '! fault' in output) and want != '4':
        wrong.append('crashed')
    elif code == 2 and want != '2':
        wrong.append('a script command failed')
    elif want != 'any' and str(code) != want:
        wrong.append('exit code %s, expected %s' % (code, want))
    wrong += failed[:3]
    for value in head.get('expect-output', []):
        if fill(value) not in output:
            wrong.append('output lacks "%s"' % value)
    for value in head.get('reject-output', []):
        if fill(value) in output:
            wrong.append('output has "%s"' % value)
    for value in head.get('expect-file', []):
        parts = value.split(None, 1)
        name = fill(parts[0])
        if not os.path.exists(name):
            wrong.append('no file %s' % parts[0])
        elif len(parts) > 1 and parts[1].encode('cp1252') not in open(name, 'rb').read():
            wrong.append('%s lacks "%s"' % (parts[0], parts[1]))
    for value in head.get('reject-file', []):
        if os.path.lexists(fill(value)):
            wrong.append('%s is still there' % value)
    return wrong


def run(path, a):
    name = os.path.splitext(os.path.basename(path))[0]
    work = os.path.join(a.out, name)
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    log = os.path.join(work, 'log.txt')
    start = time.time()
    try:
        head, command, env, fill = prepare(path, open(path, encoding='utf-8').read(), work)
    except (BadScript, OSError, ValueError) as e:
        return name, ['bad script: %s' % e], 0, log
    limit = float(head.get('timeout', [a.timeout])[-1])
    with open(log, 'w') as f:
        p = subprocess.Popen([a.bin] + command, stdin=subprocess.DEVNULL, stdout=f, stderr=subprocess.STDOUT, env=env,
                             cwd=work, start_new_session=True)
        try:
            code = p.wait(limit)
        except subprocess.TimeoutExpired:
            os.killpg(p.pid, signal.SIGKILL)
            p.wait()
            code = 'HANG'
    output = open(log, errors='replace').read()
    return name, judge(head, code, output, fill), time.time() - start, log


def main():
    ap = argparse.ArgumentParser(description='Runs tests/scripts/*.txt in parallel.')
    ap.add_argument('--bin', default=os.path.join(ROOT, 'build/macwin3'))
    ap.add_argument('--out', default=os.path.join(ROOT, 'local/scripts'))
    ap.add_argument('--jobs', type=int, default=6)
    ap.add_argument('--timeout', type=float, default=30)
    ap.add_argument('-v', '--verbose', action='store_true', help='print the last lines of the log of a failed run')
    ap.add_argument('names', nargs='*')
    a = ap.parse_args()
    a.out, a.bin = os.path.abspath(a.out), os.path.abspath(a.bin)
    a.jobs = max(1, min(a.jobs, 6))
    if not os.path.exists(a.bin):
        print('no program %s; build it first or pass --bin' % a.bin)
        return 2
    every = sorted(os.path.join(SCRIPTS, f) for f in os.listdir(SCRIPTS) if f.endswith('.txt'))
    paths = [] if a.names else every
    for n in a.names:
        found = [os.path.abspath(n)] if os.path.isfile(n) else [p for p in every if n.lower() in os.path.basename(p).lower()]
        if not found:
            print('no script matches "%s"' % n)
            return 1
        paths += [p for p in found if p not in paths]
    os.makedirs(a.out, exist_ok=True)
    bad, start = 0, time.time()
    with cf.ThreadPoolExecutor(a.jobs) as ex:
        for name, wrong, secs, log in ex.map(lambda p: run(p, a), paths):
            bad += bool(wrong)
            print('%-30s %-4s %4.1fs %s' % (name, 'FAIL' if wrong else 'ok', secs, ' | '.join(w[:160] for w in wrong)), flush=True)
            if wrong:
                print('    log: %s' % log)
                if a.verbose and os.path.exists(log):
                    print(''.join('    | ' + l for l in open(log, errors='replace').readlines()[-25:]), end='')
    print('%d of %d scripts passed in %.0f s' % (len(paths) - bad, len(paths), time.time() - start))
    return bad != 0


if __name__ == '__main__':
    sys.exit(main())
