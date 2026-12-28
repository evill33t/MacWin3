#!/usr/bin/env python3
"""Makes Mac apps with "macwin3 --make-app" and tools/make_app.sh, starts them and checks what they contain.

  tests/packaging_test.py [--bin build/macwin3] [--out DIR] [--jobs N] [--ctest BUILD-DIR] [--keep] [NAME...]

The Windows programs are assembled here, so nothing from local/apps is needed: they create OUT.TXT, read the first
digit of DATA.INI, both in their own folder, and return it plus ten times their version. The exit code of a made
app therefore tells which program ran on whose data. Everything is written below DIR, which is also the home folder;
the results of a test stay there when it failed, or with --keep.
--ctest also runs unit tests the way ctest does and checks that they write nothing into the project folder.
Exit status 0 when every check passed.
"""
import argparse, concurrent.futures as cf, inspect, os, plistlib, resource, shutil, signal, struct, subprocess, sys, time, traceback

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def program(version=1, title='Tester', module=None, imports=(), wait=False, library=False, pad=0):
    """The bytes of a small NE program. wait: it starts to work when there is a file GO.TXT."""
    data = b'OUT.TXT\0DATA.INI\0GO.TXT\0\0'
    out, ini, go, buf = 0, 8, 17, 24
    code = b''
    if wait:                                                          # again: open GO.TXT; jc again
        code += b'\xB8\x00\x3D\xBA' + struct.pack('<H', go) + b'\xCD\x21\x72\xF6'
    code += b'\xB4\x3C\x31\xC9\xBA' + struct.pack('<H', out) + b'\xCD\x21'              # create OUT.TXT
    code += b'\x89\xC3\xB4\x3E\xCD\x21'                                                 # close it
    code += b'\xB8\x00\x3D\xBA' + struct.pack('<H', ini) + b'\xCD\x21\x72\x15'          # open DATA.INI; jc fail
    code += b'\x89\xC3\xB4\x3F\xB9\x01\x00\xBA' + struct.pack('<H', buf) + b'\xCD\x21'  # read one byte
    code += b'\xA0' + struct.pack('<H', buf) + b'\x04' + struct.pack('b', version * 10 - 48) + b'\xB4\x4C\xCD\x21'
    code += b'\xB8\x63\x4C\xCD\x21'                                                     # fail: return 99
    code += b'\x90' * pad

    def pascal(s):
        s = s.encode('cp1252')
        return bytes([len(s)]) + s
    names = pascal((module or title).upper()) + b'\0\0\0'
    impNames, impTable = b'\0', b''
    for i in imports:
        impTable += struct.pack('<H', len(impNames))
        impNames += pascal(i)
    ne, segTab = 0x40, 0x40
    resTab = resident = segTab + 16
    refTab = resident + len(names)
    impTab = refTab + len(impTable)
    entries = impTab + len(impNames)
    nonRes = pascal(title) + b'\0\0\0'
    tail = ne + entries + 2
    codeAt = (tail + len(nonRes) + 15) // 16
    dataAt = codeAt + (len(code) + 15) // 16
    head = struct.pack('<2sBBHHI16HIHHHBB', b'NE', 5, 10, entries, 2, 0,
                       0x8302 if library else 0x0302, 2, 0x400, 0x2000, 0, 1, 0, 2, 2, len(imports), len(nonRes),
                       segTab, resTab, resident, refTab, impTab, tail, 0, 4, 0, 2, 0)
    head = head.ljust(0x3E, b'\0') + struct.pack('<H', 0x030A)
    segs = struct.pack('<HHHH', codeAt, len(code), 0x0050, len(code)) + struct.pack('<HHHH', dataAt, len(data), 0x0051, len(data))
    f = b'MZ'.ljust(0x18, b'\0') + struct.pack('<H', 0x40)
    f = f.ljust(0x3C, b'\0') + struct.pack('<I', ne) + head + segs + names + impTable + impNames + b'\0\0' + nonRes
    f = f.ljust(codeAt * 16, b'\0') + code
    return f.ljust(dataAt * 16, b'\0') + data


def write(path, contents=b''):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'wb') as f:
        f.write(contents if isinstance(contents, bytes) else contents.encode())
    return path


def read(path):
    with open(path, 'rb') as f:
        return f.read()


class Test:
    def __init__(self, name, a):
        self.a, self.name, self.bad, self.checks = a, name, [], 0
        self.dir = os.path.join(a.out, name)
        self.c = self.path('Win/drive_c')
        self.env = dict(os.environ, MACWIN3_NOSOUND='1', MACWIN3=a.bin, HOME=self.path('home'), CFFIXED_USER_HOME=self.path('home'))
        self.output, self.started = '', []

    def path(self, *parts):
        return os.path.join(self.dir, *parts)

    def check(self, ok, what):
        self.checks += 1
        if not ok:
            self.bad.append('line %d: %s' % (inspect.stack()[1].lineno, what))
        return ok

    def folder(self, name, exe='TESTER.EXE', data='1', **kw):
        """A program folder; returns the path of the program."""
        write(self.path(name, 'DATA.INI'), data)
        return write(self.path(name, exe), program(**kw))

    def call(self, *words, **kw):
        p = subprocess.run([str(w) for w in words], stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=self.env, timeout=60, **kw)
        self.output = p.stdout.decode('utf-8', 'replace')
        return p.returncode

    def background(self, *words):
        """Starts a program that goes on; it is stopped at the end of the test."""
        p = subprocess.Popen([str(w) for w in words], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=self.env)
        self.started.append(p)
        return p

    def make(self, exe, out, *more, **kw):
        return self.call(self.a.bin, '--container', self.c, '--make-app', exe, '-o', out, *more, **kw)

    def sealed(self, app):
        return self.call('/usr/bin/codesign', '--verify', '--deep', '--strict', app) == 0

    def info(self, app):
        with open(os.path.join(app, 'Contents/Info.plist'), 'rb') as f:
            return plistlib.load(f)

    def data(self, app):
        return os.path.join(os.path.dirname(self.c), 'Programs', self.info(app)['CFBundleIdentifier'])

    def start(self, app, *more):
        return self.call(os.path.join(app, 'Contents/MacOS/macwin3'), '--container', self.c, '--headless', *more)

    def good(self, app, code):
        """The app is complete, starts, and its program returns the code."""
        if not self.check(os.path.isdir(app), 'there is no ' + app):
            return False
        ok = self.sealed(app)
        self.check(ok, 'the signature of %s is broken: %s' % (app, self.output.strip()))
        got = self.start(app)
        return self.check(got == code, '%s returned %s instead of %s: %s' % (app, got, code, self.output.strip())) and ok

    def tidy(self, folder, *names):
        """The folder holds just these names, nothing hidden either."""
        self.check(sorted(os.listdir(folder)) == sorted(names), 'in %s: %s' % (folder, sorted(os.listdir(folder))))


# ---- the tests; the name of each function is that of the test --------------------------------------------------

def basics(t):
    exe = t.folder('prog', data='3')
    os.makedirs(t.path('prog/SAVES'))
    write(t.path('prog/Тест-файл.txt'), 'x')
    write(t.path('prog/SUB/DEEP.TXT'), 'deep')
    os.chmod(exe, 0o444)
    t.check(t.make(exe, t.path('out')) == 0, t.output)
    app = t.path('out/Tester.app')
    t.good(app, 13)
    t.tidy(t.path('out'), 'Tester.app')
    t.check(os.path.realpath(app) in t.output or t.make(exe, t.path('out')) == 0 and os.path.realpath(app) in t.output, 'the path is not printed')
    files = os.path.join(app, 'Contents/Resources/Program')
    t.check(sorted(os.listdir(files)) == sorted(['DATA.INI', 'SAVES', 'SUB', 'TESTER.EXE', 'Тест-файл.txt']), str(os.listdir(files)))
    t.check(os.path.exists(os.path.join(t.data(app), 'OUT.TXT')), 'the program did not write into its data folder')
    t.check(os.path.isdir(os.path.join(t.data(app), 'SAVES')), 'the empty folder did not arrive')
    t.check(read(os.path.join(t.data(app), 'SUB/DEEP.TXT')) == b'deep', 'SUB/DEEP.TXT did not arrive')
    t.check(t.call(t.a.bin, '--version') == 0 and t.output == 'MacWin3 %s\n' % t.info(app)['CFBundleVersion'], '--version: ' + t.output)
    # The container may be given in every way a folder can be.
    for more in (['--container=' + t.path('Other/c')], ['--container', t.path('Third/c/')]):
        t.check(t.call(os.path.join(app, 'Contents/MacOS/macwin3'), '--headless', *more) == 13, t.output)
    for d in ('Other', 'Third'):
        t.check(sorted(os.listdir(t.path(d))) == ['Programs', 'c'], '%s: %s' % (d, os.listdir(t.path(d))))
    t.check(not os.path.exists(t.path('home/Library/Application Support/MacWin3/Programs')), 'written into the home folder')
    # Things no app can be made of have an exit code of their own.
    t.check(t.make(write(t.path('dos/DOS.EXE'), b'MZ' + b'\0' * 200), t.path('out2')) == 2, t.output)
    t.check(t.make(write(t.path('dos/LIB.EXE'), program(library=True)), t.path('out2')) == 2, t.output)
    t.check(t.make(t.path('dos/NONE.EXE'), t.path('out2')) == 1, t.output)
    # A missing library is named.
    t.check(t.make(t.folder('needs', title='Needer', imports=('KERNEL', 'NOSUCH')), t.path('out3')) == 0 and 'NOSUCH.DLL' in t.output, t.output)
    t.check('KERNEL' not in t.output, t.output)


def renew_from_inside(t):
    """The program is the one in the app that is being replaced."""
    exe = t.folder('prog', data='4')
    write(t.path('prog/HELP.HLP'), 'help')
    app = t.path('out/Tester.app')
    t.make(exe, t.path('out'))
    t.good(app, 14)
    write(os.path.join(t.data(app), 'DATA.INI'), '5')
    ident = t.info(app)['CFBundleIdentifier']
    shutil.rmtree(t.path('prog'))
    for more in ([], ['--program-only']):
        t.check(t.make('Tester.app/Contents/Resources/Program/TESTER.EXE', '.', *more, cwd=t.path('out')) == 0, t.output)
        t.check(sorted(os.listdir(os.path.join(app, 'Contents/Resources/Program'))) == ['DATA.INI', 'HELP.HLP', 'TESTER.EXE'], 'files are missing')
        t.good(app, 15)
        t.check(t.info(app)['CFBundleIdentifier'] == ident, 'the app has lost its data')
        t.tidy(t.path('out'), 'Tester.app')
    # The runtime can be the one of the app as well, and the new app can be somewhere else.
    t.check(t.call(os.path.join(app, 'Contents/MacOS/macwin3'), '--make-app', os.path.join(app, 'Contents/Resources/Program/TESTER.EXE'),
                   '-o', t.path('out2'), '--container', t.c) == 0, t.output)
    t.good(t.path('out2/Tester.app'), 15)
    t.check(t.info(t.path('out2/Tester.app'))['CFBundleIdentifier'] == ident, 'the app in the other folder has lost its data')
    # An app with a name of its own, or renamed in the Finder, is still that app.
    t.check(t.make(os.path.join(app, 'Contents/Resources/Program/TESTER.EXE'), t.path('named'), '--name', 'Mine/Yours') == 0, t.output)
    own = t.info(t.path('named/Mine-Yours.app'))['CFBundleIdentifier']
    t.check(own != ident, 'another name, but the same data')
    for before, after, title in (('Mine-Yours', 'Mine-Yours', 'Mine/Yours'), ('Mine-Yours', 'Моё', 'Моё')):
        os.rename(t.path('named', before + '.app'), t.path('named', after + '.app'))
        t.check(t.make(t.path('named', after + '.app/Contents/Resources/Program/TESTER.EXE'), t.path('named')) == 0, t.output)
        t.tidy(t.path('named'), after + '.app')
        t.good(t.path('named', after + '.app'), 14)
        info = t.info(t.path('named', after + '.app'))
        t.check((info['CFBundleIdentifier'], info['CFBundleName']) == (own, title), str(info))
    # Not into the app itself, which would break it: that is where one is after "cd".
    t.check(t.make('TESTER.EXE', '.', cwd=os.path.join(app, 'Contents/Resources/Program')) == 1, t.output)
    t.good(app, 15)
    # A program elsewhere in the app that would be replaced: nothing may get lost.
    write(os.path.join(app, 'Contents/Resources/Program/OLD/TESTER.EXE'), program())
    t.check(t.make(os.path.join(app, 'Contents/Resources/Program/OLD/TESTER.EXE'), t.path('out')) == 1, t.output)
    t.check(os.path.exists(os.path.join(app, 'Contents/Resources/Program/HELP.HLP')), 'the old app is gone')


def failure_keeps_old(t):
    """Whatever goes wrong, the old app stays and nothing unfinished is left."""
    exe = t.folder('prog', data='1')
    app = t.path('out/Tester.app')
    t.make(exe, t.path('out'))
    t.good(app, 11)
    write(t.path('prog/DATA.INI'), '2')

    def failed(what, code=1):
        t.check(code == 1, '%s: exit code %s: %s' % (what, code, t.output))
        t.good(app, 11)
        t.tidy(t.path('out'), 'Tester.app')
    locked = write(t.path('prog/LOCKED.DAT'), 'x')
    os.chmod(locked, 0)
    failed('unreadable file', t.make(exe, t.path('out')))
    t.check(t.make(exe, t.path('new')) == 1 and 'LOCKED.DAT' in t.output, t.output)
    t.tidy(t.path('new'))
    os.chmod(locked, 0o600)
    os.makedirs(t.path('prog/SHUT'))
    os.chmod(t.path('prog/SHUT'), 0)
    failed('unreadable folder', t.make(exe, t.path('out')))
    os.chmod(t.path('prog/SHUT'), 0o700)
    os.chmod(exe, 0)
    failed('unreadable program', t.make(exe, t.path('out')))
    os.chmod(exe, 0o600)

    # Writing fails in the middle, as on a full disk: first in a program file, then in the runtime.
    def limit(n):
        def f():
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
            resource.setrlimit(resource.RLIMIT_FSIZE, (n, n))
        return f
    size = os.path.getsize(t.a.bin)
    write(t.path('prog/BIG.DAT'), b'\0' * (size + 100000))
    failed('no room for a file', t.make(exe, t.path('out'), preexec_fn=limit(size + 50000)))
    failed('no room for the runtime', t.make(exe, t.path('out'), preexec_fn=limit(size - 50000)))
    os.remove(t.path('prog/BIG.DAT'))
    # Files that somebody added to the old app are not thrown away with it.
    extra = write(os.path.join(app, 'Contents/Resources/Program/MINE.TXT'), 'mine')
    t.check(t.make(exe, t.path('out')) == 1 and os.path.exists(extra), 'a changed app was replaced')
    os.remove(extra)
    # And now it works.
    t.check(t.make(exe, t.path('out')) == 0, t.output)
    t.good(app, 12)
    # Something else of that name is never touched.
    write(t.path('other/Tester.app/Contents/Resources/Program/KEEP.TXT'), 'keep')
    t.check(t.make(exe, t.path('other'), '--name', 'Tester') == 1, t.output)
    t.tidy(t.path('other'), 'Tester.app')
    t.check(read(t.path('other/Tester.app/Contents/Resources/Program/KEEP.TXT')) == b'keep', 'a foreign app was changed')
    os.symlink(app, t.path('other/Linked.app'))
    t.check(t.make(exe, t.path('other'), '--name', 'Linked') == 1 and os.path.islink(t.path('other/Linked.app')), t.output)
    t.good(app, 12)


def interruption(t):
    exe = t.folder('prog', data='1')
    write(t.path('prog/BIG.DAT'), b'\0' * 30000000)
    app = t.path('out/Tester.app')
    t.make(exe, t.path('out'))
    t.good(app, 11)
    command = [t.a.bin, '--container', t.c, '--make-app', exe, '-o', t.path('out')]
    for sig in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP, signal.SIGKILL):
        for delay in (0, 0.05, 0.15, 0.4):
            p = t.background(*command)
            limit = time.time() + 5
            while p.poll() is None and time.time() < limit and not any(n.startswith('.macwin3-') for n in os.listdir(t.path('out'))):
                time.sleep(0.002)
            time.sleep(delay)
            p.send_signal(sig)
            code = p.wait(20)
            t.check(code in (0, 128 + sig, -sig), '%s after %s s: exit code %s' % (sig, delay, code))
            if not t.good(app, 11):
                return
            if sig != signal.SIGKILL:
                t.tidy(t.path('out'), 'Tester.app')
    # What a killed process leaves behind goes away with the next one. An old app that was moved aside comes back,
    # also when nothing else works.
    dead = subprocess.Popen(['/usr/bin/true'])
    dead.wait()
    os.makedirs(t.path('out/.macwin3-%d/old' % dead.pid))
    os.rename(app, t.path('out/.macwin3-%d/old/Tester.app' % dead.pid))
    os.chmod(t.path('prog/BIG.DAT'), 0)
    alive = t.path('out/.macwin3-%d' % os.getpid())
    os.makedirs(alive)
    t.check(t.make(exe, t.path('out')) == 1, t.output)
    t.good(app, 11)
    t.tidy(t.path('out'), 'Tester.app', os.path.basename(alive))


def links(t):
    exe = t.folder('prog', data='6')
    write(t.path('elsewhere/LIB.DLL'), 'library')
    write(t.path('elsewhere/more/A.TXT'), 'a')
    os.symlink('../elsewhere/LIB.DLL', t.path('prog/LIB.DLL'))
    os.symlink('../elsewhere/more', t.path('prog/MORE'))
    os.symlink('..', t.path('prog/ROUND'))
    os.symlink('nowhere', t.path('prog/BROKEN.DAT'))
    os.mkfifo(t.path('prog/PIPE'))
    os.makedirs(t.path('desk'))
    os.symlink('../prog/TESTER.EXE', t.path('desk/Shortcut.exe'))
    for i, more in enumerate(([], ['--program-only'])):
        out = t.path('out%d' % i)
        t.check(t.make(t.path('desk/Shortcut.exe'), out, *more) == 0, t.output)
        files = os.path.join(out, 'Tester.app/Contents/Resources/Program')
        t.check(sorted(os.listdir(files)) == [['DATA.INI', 'LIB.DLL', 'MORE', 'TESTER.EXE'], ['LIB.DLL', 'TESTER.EXE']][i], str(os.listdir(files)))
        t.check(all(not os.path.islink(os.path.join(d, n)) for d, _, ns in os.walk(files) for n in ns), 'links in the app')
        if not more:
            for n in ('ROUND', 'BROKEN.DAT', 'PIPE'):
                t.check('left out ' + n in t.output, '%s is not mentioned: %s' % (n, t.output))
            t.check(read(os.path.join(files, 'MORE/A.TXT')) == b'a', 'MORE/A.TXT is missing')
        t.good(os.path.join(out, 'Tester.app'), 16)            # the same app, so the data of the first is there


def output_inside(t):
    """The output folder is in the program's folder, or is that folder."""
    exe = t.folder('prog', data='7')
    for round in range(2):
        for out in ('out/deep', '.', 'out'):
            t.check(t.make(exe, t.path('prog', out)) == 0, t.output)
            app = os.path.normpath(t.path('prog', out, 'Tester.app'))
            t.good(app, 17)
            files = [os.path.relpath(os.path.join(d, n), app) for d, dirs, ns in os.walk(app) for n in ns + dirs]
            t.check(sorted(os.listdir(os.path.join(app, 'Contents/Resources/Program'))) == ['DATA.INI', 'TESTER.EXE'], str(sorted(files)))
    t.tidy(t.path('prog'), 'DATA.INI', 'TESTER.EXE', 'Tester.app', 'out')


def identifiers(t):
    """Different programs never share a data folder."""
    apps = {}
    long = 'n' * 230
    for i, (name, version) in enumerate((('Тетрадь', 1), ('計算機', 2), ('Café', 1), ('Caf', 2), (long, 1), (long[:-1], 2)), 1):
        exe = t.folder('p%d' % i, data=str(i), version=version)
        t.check(t.make(exe, t.path('out'), '--name', name) == 0, t.output)
        apps[t.path('out', name + '.app')] = version * 10 + i
    # The same program with the same title, but other files beside it.
    for i in (7, 8):
        t.check(t.make(t.folder('p%d' % i, data=str(i)), t.path('out%d' % i)) == 0, t.output)
        apps[t.path('out%d/Tester.app' % i)] = 10 + i
    for round in range(2):
        for app, code in apps.items():
            t.good(app, code)
    idents = [t.info(a)['CFBundleIdentifier'] for a in apps if os.path.isdir(a)]
    t.check(len(set(idents)) == len(apps), str(idents))
    t.check(all(set(i) <= set('abcdefghijklmnopqrstuvwxyz0123456789-.') for i in idents), str(idents))
    # Made again, also elsewhere, an app is still the same app; from a link, too.
    first = t.info(t.path('out7/Tester.app'))['CFBundleIdentifier']
    os.symlink('p7', t.path('link7'))
    for exe, out in (('p7/TESTER.EXE', 'out7'), ('p7/tester.exe', 'again'), ('link7/TESTER.EXE', 'again2')):
        t.check(t.make(t.path(exe), t.path(out)) == 0, t.output)
        t.check(t.info(t.path(out, 'Tester.app'))['CFBundleIdentifier'] == first, exe + ' became another app')


def data_folder(t):
    """An update brings what is new and leaves alone what was changed or deleted."""
    exe = t.folder('prog', data='1')
    for n in ('KEPT.TXT', 'GONE.TXT', 'SAME.DLL', 'GONE2.TXT'):
        write(t.path('prog', n), 'old')
    app = t.path('out/Tester.app')
    t.make(exe, t.path('out'))
    t.good(app, 11)
    data = t.data(app)
    # The program or an installer changed its files.
    patched = program(version=5, pad=17)
    write(os.path.join(data, 'TESTER.EXE'), patched)
    write(os.path.join(data, 'KEPT.TXT'), 'mine')
    os.remove(os.path.join(data, 'GONE.TXT'))
    t.good(app, 51)
    t.good(app, 51)
    t.check(read(os.path.join(data, 'TESTER.EXE')) == patched, 'the changed program was put back')
    t.check(not os.path.exists(os.path.join(data, 'GONE.TXT')), 'the deleted file came back')
    # A new version: other contents of the same length, too.
    for n in ('KEPT.TXT', 'GONE.TXT', 'SAME.DLL', 'NEW.TXT', 'DIR/NEW2.TXT'):
        write(t.path('prog', n), 'new')
    write(t.path('prog/DATA.INI'), '2')
    t.check(t.make(exe, t.path('out')) == 0, t.output)
    t.good(app, 52)
    for n, want in (('KEPT.TXT', b'mine'), ('SAME.DLL', b'new'), ('NEW.TXT', b'new'), ('DIR/NEW2.TXT', b'new'), ('TESTER.EXE', patched)):
        path = os.path.join(data, n)
        t.check(os.path.exists(path) and read(path) == want, '%s: %s expected' % (n, want))
    t.check(not os.path.exists(os.path.join(data, 'GONE.TXT')), 'the deleted file came back with the update')
    # An unchanged program is updated, even with one of the same size; a deleted one comes back.
    write(os.path.join(data, 'TESTER.EXE'), read(exe))
    write(exe, program(version=3))
    t.check(t.make(exe, t.path('out')) == 0, t.output)
    t.good(app, 32)
    os.remove(os.path.join(data, 'TESTER.EXE'))
    t.good(app, 32)
    shutil.rmtree(data)
    t.good(app, 32)
    t.check(read(os.path.join(data, 'KEPT.TXT')) == b'new', 'the program does not start afresh')
    # The first start is interrupted or the disk is full: there is a message, and the next start completes it.
    shutil.rmtree(data)
    write(os.path.join(data, 'DATA.INI'), '2')
    os.chmod(data, 0o500)
    t.check(t.start(app) == 1 and 'cannot copy' in t.output, t.output)
    os.chmod(data, 0o700)
    t.good(app, 32)
    t.check(not any(n.startswith('.macwin3-') for n in os.listdir(data)), str(os.listdir(data)))
    # Two at once.
    shutil.rmtree(data)
    write(t.path('prog/BIG.DAT'), b'\0' * 20000000)
    t.make(exe, t.path('out'))
    runs = [t.background(os.path.join(app, 'Contents/MacOS/macwin3'), '--container', t.c, '--headless') for _ in range(3)]
    t.check([p.wait(30) for p in runs] == [32] * 3, 'starts at the same time')


def spelling(t):
    """A newer version whose files are the same names in small letters."""
    exe = t.folder('prog', data='1')
    write(t.path('prog/HELP.HLP'), 'old')
    app = t.path('out/Tester.app')
    t.make(exe, t.path('out'))
    t.good(app, 11)
    os.remove(exe)
    os.remove(t.path('prog/HELP.HLP'))
    write(t.path('prog/tester.exe'), program(version=2))
    write(t.path('prog/Help.hlp'), 'new')
    t.check(t.make(t.path('prog/tester.exe'), t.path('out')) == 0, t.output)
    t.tidy(t.path('out'), 'Tester.app')
    t.good(app, 21)
    t.check(read(os.path.join(t.data(app), 'HELP.HLP')) == b'new', 'HELP.HLP is still the old one')


def same_names(t):
    """Two programs with one title, file name and module name: neither the app nor the data of the first is touched."""
    one, two = t.folder('one', data='1'), t.folder('two', data='2', version=2)
    app, other = t.path('out/Tester.app'), t.path('out/Tester (TESTER).app')
    t.check(t.make(one, t.path('out')) == 0, t.output)
    t.good(app, 11)
    write(os.path.join(t.data(app), 'DATA.INI'), '5')
    for round in range(2):
        t.check(t.make(two, t.path('out')) == 0 and 'another folder' in t.output, t.output)
        t.tidy(t.path('out'), 'Tester.app', 'Tester (TESTER).app')
        t.good(app, 15)
        t.good(other, 22)
    t.check(t.make(two, t.path('out'), '--name', 'Tester') == 1 and '--replace' in t.output, t.output)
    t.good(app, 15)
    # A folder that was only moved is no other program, and --replace says that it is a newer version.
    os.rename(t.path('one'), t.path('moved'))
    t.check(t.make(t.path('moved/TESTER.EXE'), t.path('out')) == 0 and 'note' not in t.output, t.output)
    write(t.path('moved/TESTER.EXE'), program(version=3))
    t.check(t.make(t.path('moved/TESTER.EXE'), t.path('out')) == 0 and 'note' not in t.output, t.output)
    t.good(app, 35)
    write(t.path('new/TESTER.EXE'), program(version=4))
    t.check(t.make(t.path('new/TESTER.EXE'), t.path('out'), '--replace') == 0, t.output)
    t.tidy(t.path('out'), 'Tester.app', 'Tester (TESTER).app')
    t.good(app, 45)
    # Renewed from the inside, the app would lose what lies elsewhere in it.
    for n in ('Contents/MINE.TXT', 'Contents/Resources/Program/.mine', 'Contents/Resources/Program/My.app/Contents/x'):
        extra = write(os.path.join(app, n), 'mine')
        t.check(t.make(os.path.join(app, 'Contents/Resources/Program/TESTER.EXE'), t.path('out')) == 1 and os.path.exists(extra), n + ': ' + t.output)
        os.remove(extra)
    shutil.rmtree(os.path.join(app, 'Contents/Resources/Program/My.app'))
    t.check(t.make(os.path.join(app, 'Contents/Resources/Program/TESTER.EXE'), t.path('out')) == 0, t.output)
    t.good(app, 45)


def changed_meanwhile(t):
    """Somebody puts something else in the place of the old app, or into it, while the new one is being made."""
    exe = t.folder('prog', data='1')
    app = t.path('out/Tester.app')
    runtime = [t.a.bin, '--make-app', exe, '-o', t.path('out'), '--container', t.c]
    for what in ('another app', 'a new file'):
        t.check(t.make(exe, t.path('out')) == 0, t.output)
        p = t.background(*runtime)
        limit = time.time() + 20
        while p.poll() is None and time.time() < limit and not any(n.startswith('.macwin3-') for n in os.listdir(t.path('out'))):
            time.sleep(0.002)
        if what == 'another app':
            os.rename(app, t.path('kept.app'))
            write(t.path('other/Contents/MINE.TXT'), 'mine')
            os.rename(t.path('other'), app)
        else:
            write(os.path.join(app, 'Contents/MINE.TXT'), 'mine')
        code = p.wait(60)
        t.check(code == 1, '%s: returned %s' % (what, code))
        t.check(os.path.exists(os.path.join(app, 'Contents/MINE.TXT')), what + ' was deleted')
        t.tidy(t.path('out'), 'Tester.app')
        shutil.rmtree(app)


def older_versions(t):
    """Apps and data folders from before every app had an identifier of its own."""
    programs = os.path.join(os.path.dirname(t.c), 'Programs')
    apps = []
    for i, name in enumerate(('Тетрадь', '計算機'), 1):
        exe = t.folder('p%d' % i, exe='PROG%d.EXE' % i, version=i, data=str(i), title='Prog')
        t.check(t.make(exe, t.path('out'), '--name', name) == 0, t.output)
        app = t.path('out', name + '.app')
        info = t.info(app)
        info['CFBundleIdentifier'] = 'org.macwin3.app.program'
        with open(os.path.join(app, 'Contents/Info.plist'), 'wb') as f:
            plistlib.dump(info, f)
        os.path.exists(os.path.join(app, 'Contents/Resources/Files.plist')) and os.remove(os.path.join(app, 'Contents/Resources/Files.plist'))
        t.call('/usr/bin/codesign', '--force', '--sign', '-', app)
        write(os.path.join(programs, 'org.macwin3.app.program/PROG%d.EXE' % i), program(version=i, title='Prog'))
        apps.append((exe, name, app))
    write(os.path.join(programs, 'org.macwin3.app.program/DATA.INI'), '7')
    write(os.path.join(programs, 'org.macwin3.app.program/LETTER.TXT'), 'dear')
    for round in range(2):                 # made twice before the first start
        for exe, name, app in apps:
            t.check(t.make(exe, t.path('out'), '--name', name) == 0, t.output)
    for i, (exe, name, app) in enumerate(apps, 1):
        t.good(app, 10 * i + 7)
        t.check(os.path.exists(os.path.join(t.data(app), 'LETTER.TXT')), 'the old data did not come along')
        write(os.path.join(t.data(app), 'DATA.INI'), str(i))
    for i, (exe, name, app) in enumerate(apps, 1):
        t.good(app, 11 * i)
    t.check(read(os.path.join(programs, 'org.macwin3.app.program/DATA.INI')) == b'7', 'the old folder was changed')


def whole_folder(t):
    """tools/make_app.sh --all, with two versions of a program."""
    script = os.path.join(ROOT, 'tools/make_app.sh')
    write(t.path('progs/DATA.INI'), '1')
    write(t.path('progs/TESTER.EXE'), program())
    write(t.path('progs/TESTOLD.EXE'), program(version=2))
    write(t.path('progs/DOS.EXE'), b'MZ' + b'\0' * 200)
    listing = None
    for round in range(2):
        t.check(t.call(script, '--all', t.path('progs'), '-o', t.path('out'), '--container', t.c) == 0, t.output)
        t.check('2 apps made, 1 files skipped' in t.output, t.output)
        t.check(len(os.listdir(t.path('out'))) == 2, str(os.listdir(t.path('out'))))
        now = {n: t.info(t.path('out', n))['MacWin3Program'] for n in os.listdir(t.path('out'))}
        t.check(sorted(now.values()) == ['Program/TESTER.EXE', 'Program/TESTOLD.EXE'], str(now))
        t.check(listing in (None, now), 'the names changed: %s, %s' % (listing, now))
        listing = now
        for n, exe in now.items():
            t.good(t.path('out', n), 99)
    # A failure is one, also among others that work.
    os.chmod(t.path('progs/TESTOLD.EXE'), 0)
    t.check(t.call(script, '--all', t.path('progs'), '-o', t.path('out'), '--container', t.c) == 1 and '1 failed' in t.output, t.output)
    os.chmod(t.path('progs/TESTOLD.EXE'), 0o600)
    # One name for two programs: the second is refused.
    t.check(t.make(t.path('progs/TESTER.EXE'), t.path('named'), '--name', 'One') == 0, t.output)
    write(t.path('two/OTHER.EXE'), program(version=3))
    t.check(t.make(t.path('two/OTHER.EXE'), t.path('named'), '--name', 'One') == 1, t.output)
    t.good(t.path('named/One.app'), 11)
    # The same file name, but another program inside.
    t.check(t.make(t.folder('third', title='Tester', module='OTHER'), t.path('named'), '--name', 'One') == 1, t.output)


def running(t):
    """The app is replaced while its program runs."""
    exe = t.folder('prog', data='1', wait=True)
    app = t.path('out/Tester.app')
    t.make(exe, t.path('out'))
    p = t.background(os.path.join(app, 'Contents/MacOS/macwin3'), '--container', t.c, '--headless')
    limit = time.time() + 20
    while not os.path.exists(os.path.join(t.data(app), '.macwin3.plist')) and time.time() < limit:
        time.sleep(0.02)
    time.sleep(1)
    write(exe, program(version=2))
    write(t.path('prog/DATA.INI'), '2')
    t.check(t.make(exe, t.path('out')) == 0, t.output)
    t.check(p.poll() is None, 'the running program ended with %s' % p.returncode)
    t.good(app, 22)                                     # the new version beside the old one
    write(os.path.join(t.data(app), 'GO.TXT'))
    try:
        code = p.wait(20)
    except subprocess.TimeoutExpired:
        code = 'HANG'
    t.check(code == 12, 'the running program returned %s' % code)


def ctest_folder(t):
    """Unit tests started by ctest write nothing into the project."""
    if not t.a.ctest or not shutil.which('ctest'):
        return
    before = set(os.listdir(ROOT))
    code = t.call('ctest', '--test-dir', os.path.abspath(t.a.ctest), '-j3', '-R', '^(controls_test|gdi_test|text_test|theme_sheet)$')
    t.check(code == 0 and '100% tests passed' in t.output and 'out of 4' in t.output, t.output)
    new = sorted(set(os.listdir(ROOT)) - before)
    t.check(not new, 'new in the project folder: %s' % new)


TESTS = [basics, renew_from_inside, failure_keeps_old, interruption, links, output_inside, identifiers, data_folder, spelling, same_names, changed_meanwhile,
         older_versions, whole_folder, running, ctest_folder]


def run(f, a):
    t = Test(f.__name__, a)
    start = time.time()
    # What an earlier run made unreadable has to go as well.
    subprocess.run(['/bin/chmod', '-R', 'u+rwx', t.dir], stderr=subprocess.DEVNULL)
    shutil.rmtree(t.dir, ignore_errors=True)
    os.makedirs(t.path('home'))
    try:
        f(t)
    except Exception:
        t.bad.append(traceback.format_exc()[-400:])
    for p in t.started:
        if p.poll() is None:
            p.kill()
            p.wait()
    if not t.bad and not a.keep:                # many copies of the runtime
        shutil.rmtree(t.dir, ignore_errors=True)
    return t, time.time() - start


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--bin', default=os.path.join(ROOT, 'build/macwin3'))
    ap.add_argument('--out', default=os.path.join(ROOT, 'local/packaging'))
    ap.add_argument('--jobs', type=int, default=6)
    ap.add_argument('--ctest')
    ap.add_argument('--keep', action='store_true')
    ap.add_argument('names', nargs='*')
    a = ap.parse_args()
    a.out, a.bin = os.path.realpath(a.out), os.path.abspath(a.bin)
    chosen = [f for f in TESTS if not a.names or f.__name__ in a.names]
    bad = checks = 0
    with cf.ThreadPoolExecutor(a.jobs) as ex:
        for t, secs in ex.map(lambda f: run(f, a), chosen):
            bad += bool(t.bad)
            checks += t.checks
            print('%-18s %-5s %3d checks %5.1fs' % (t.name, 'FAIL' if t.bad else 'ok', t.checks, secs), flush=True)
            for b in t.bad:
                print('  FAIL ' + b[:500].rstrip().replace('\n', '\n       '))
    print('%d of %d packaging tests passed, %d checks' % (len(chosen) - bad, len(chosen), checks))
    return bad != 0


if __name__ == '__main__':
    sys.exit(main())
