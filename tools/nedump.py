#!/usr/bin/env python3
"""nedump.py - inspect 16-bit New Executable (NE) files.

  nedump.py FILE...                  full dump of each file
  nedump.py --brief FILE|DIR...      one line per file
  nedump.py --check FILE|DIR...      validate as Windows NE; exit 1 on a problem
  nedump.py --json FILE              everything as JSON, for other tools
  nedump.py --imports-summary DIR    imports aggregated over every NE file
                                     below DIR, most-used first

Options for all modes that print imports:
  --names PATH   learn ordinal names from an import library (.LIB), from an NE
                 DLL, or from every such file in a folder. May be repeated.
  -o FILE        write to FILE instead of standard output

In --imports-summary, an "app" is a folder directly below DIR. Files in the
folder given by --lib-dir (default SYSTEM) are system libraries: they are
counted separately, so they do not inflate the number of apps.

Only the Python standard library is used.
"""

import argparse
import collections
import json
import os
import struct
import sys

TARGET_OS = {0: "unspecified", 1: "OS/2", 2: "Windows", 3: "DOS 4.x",
             4: "Windows 386", 5: "BOSS"}

RES_TYPES = {1: "CURSOR", 2: "BITMAP", 3: "ICON", 4: "MENU", 5: "DIALOG",
             6: "STRING", 7: "FONTDIR", 8: "FONT", 9: "ACCELERATOR",
             10: "RCDATA", 11: "ERRTABLE", 12: "GROUP_CURSOR",
             14: "GROUP_ICON", 15: "NAMETABLE", 16: "VERSION"}

# Location types of a relocation: what gets patched.
RELOC_SRC = {0: "lobyte", 2: "seg16", 3: "far16:16", 5: "off16",
             11: "far16:32", 13: "off32"}

# Targets of an "OS fixup": floating point instructions the loader may patch.
OSFIXUP = {1: "FIARQQ/FJARQQ", 2: "FISRQQ/FJSRQQ", 3: "FICRQQ/FJCRQQ",
           4: "FIERQQ", 5: "FIDRQQ", 6: "FIWRQQ"}


class NotNE(Exception):
    """The file is not a New Executable."""


class DamagedNE(NotNE):
    """The file has an NE header, but its tables cannot be read."""


class NEFile:
    def __init__(self, path):
        self.path = path
        with open(path, "rb") as f:
            self.data = f.read()
        self.problems = []
        try:
            self._parse()
        except (IndexError, struct.error):
            raise DamagedNE("NE tables run past the end of the file") \
                from None

    def _parse(self):
        self._header()
        self._segments()
        self._modules()
        self.resident = self._names(self.ne + self.off_resident, None)
        self.nonresident = self._names(self.off_nonresident,
                                       self.len_nonresident)
        self._entries()
        self._resources()
        self._relocations()

    # -- low-level access ---------------------------------------------------

    def u8(self, off):
        return self.data[off]

    def u16(self, off):
        return struct.unpack_from("<H", self.data, off)[0]

    def u32(self, off):
        return struct.unpack_from("<I", self.data, off)[0]

    def pstr(self, off):
        n = self.data[off]
        return self.data[off + 1:off + 1 + n].decode("cp1252", "replace")

    # -- tables -------------------------------------------------------------

    def _header(self):
        d = self.data
        if len(d) < 0x40 or d[:2] != b"MZ":
            raise NotNE("no MZ header")
        self.ne = self.u32(0x3C)
        if self.ne + 0x40 > len(d) or d[self.ne:self.ne + 2] != b"NE":
            raise NotNE("no NE header")
        h = self.ne
        self.linker = (d[h + 2], d[h + 3])
        self.off_entry = self.u16(h + 0x04)
        self.len_entry = self.u16(h + 0x06)
        self.crc = self.u32(h + 0x08)
        self.flags = self.u16(h + 0x0C)
        self.autodata = self.u16(h + 0x0E)
        self.heap = self.u16(h + 0x10)
        self.stack = self.u16(h + 0x12)
        self.ip, self.cs = self.u16(h + 0x14), self.u16(h + 0x16)
        self.sp, self.ss = self.u16(h + 0x18), self.u16(h + 0x1A)
        self.n_segments = self.u16(h + 0x1C)
        self.n_modules = self.u16(h + 0x1E)
        self.len_nonresident = self.u16(h + 0x20)
        self.off_segments = self.u16(h + 0x22)
        self.off_resources = self.u16(h + 0x24)
        self.off_resident = self.u16(h + 0x26)
        self.off_modules = self.u16(h + 0x28)
        self.off_impnames = self.u16(h + 0x2A)
        self.off_nonresident = self.u32(h + 0x2C)
        self.n_movable = self.u16(h + 0x30)
        self.shift = self.u16(h + 0x32) or 9
        self.n_resource_segs = self.u16(h + 0x34)
        self.target_os = d[h + 0x36]
        self.other_flags = d[h + 0x37]
        self.fastload = (self.u16(h + 0x38) << self.shift,
                         self.u16(h + 0x3A) << self.shift)
        self.win_version = self.u16(h + 0x3E)

    @property
    def is_dll(self):
        return bool(self.flags & 0x8000)

    def flag_names(self):
        f = self.flags
        out = [{0: "NODATA", 1: "SINGLEDATA", 2: "MULTIPLEDATA"}.get(
            f & 3, "SHARED+PRIVATE")]
        for bit, name in ((0x04, "PPLI"), (0x08, "PROTMODE"),
                          (0x10, "8086"), (0x20, "80286"), (0x40, "80386"),
                          (0x80, "80x87"), (0x800, "SELFLOADING"),
                          (0x2000, "LINKERRORS"), (0x4000, "NONCONFORMING"),
                          (0x8000, "LIBRARY")):
            if f & bit:
                out.append(name)
        api = {0x100: "FULLSCREEN", 0x200: "WINDOWCOMPAT",
               0x300: "WINDOWAPI"}.get(f & 0x700)
        if api:
            out.append(api)
        return out

    def other_flag_names(self):
        return [n for b, n in ((1, "LONGNAMES"), (2, "WIN2_PROTMODE"),
                               (4, "PROPORTIONAL_FONT"), (8, "FASTLOAD"))
                if self.other_flags & b]

    def _segments(self):
        self.segments = []
        base = self.ne + self.off_segments
        for i in range(self.n_segments):
            sector, length, flags, minalloc = struct.unpack_from(
                "<4H", self.data, base + 8 * i)
            offset = sector << self.shift
            if sector and not length:
                length = 0x10000
            seg = {"index": i + 1, "offset": offset, "length": length,
                   "flags": flags, "minalloc": minalloc or 0x10000,
                   "relocs": collections.Counter()}
            if sector and offset + length > len(self.data):
                self.problems.append("segment %d runs past end of file"
                                     % (i + 1))
            self.segments.append(seg)

    @staticmethod
    def segment_flag_names(f):
        out = ["DATA" if f & 1 else "CODE"]
        out.append("MOVEABLE" if f & 0x10 else "FIXED")
        for bit, name in ((0x08, "ITERATED"), (0x20, "SHAREABLE"),
                          (0x40, "PRELOAD"), (0x100, "RELOC"),
                          (0x200, "DEBUG"), (0x2000, "32BIT")):
            if f & bit:
                out.append(name)
        if not f & 0x40:
            out.append("LOADONCALL")
        if f & 0x80:
            out.append("READONLY" if f & 1 else "EXECUTEONLY")
        if f & 0xF000 & ~0x2000:
            out.append("DISCARDABLE")
        return out

    def _modules(self):
        self.modules = []
        base = self.ne + self.off_modules
        names = self.ne + self.off_impnames
        for i in range(self.n_modules):
            self.modules.append(self.pstr(names + self.u16(base + 2 * i)))

    def _names(self, off, length):
        """[(name, ordinal)]; entry 0 is the module name or description."""
        out = []
        if not off or (length is not None and not length):
            return out
        end = len(self.data) if length is None else off + length
        while off < end and off < len(self.data):
            n = self.data[off]
            if not n:
                break
            out.append((self.pstr(off), self.u16(off + 1 + n)))
            off += 3 + n
        return out

    @property
    def module_name(self):
        return self.resident[0][0] if self.resident else "?"

    @property
    def description(self):
        return self.nonresident[0][0] if self.nonresident else ""

    def _entries(self):
        self.entries = []
        off = self.ne + self.off_entry
        end = off + self.len_entry
        ordinal = 1
        while off < end:
            count, kind = self.data[off], self.data[off + 1]
            off += 2
            if not count:
                break
            if not kind:                      # a gap in the ordinals
                ordinal += count
                continue
            for _ in range(count):
                flags = self.data[off]
                if kind == 0xFF:
                    seg, addr = self.data[off + 3], self.u16(off + 4)
                    off += 6
                else:
                    seg, addr = kind, self.u16(off + 1)
                    off += 3
                self.entries.append({
                    "ordinal": ordinal, "exported": bool(flags & 1),
                    "shared_data": bool(flags & 2), "params": flags >> 3,
                    "movable": kind == 0xFF,
                    "constant": kind == 0xFE, "segment": seg,
                    "offset": addr})
                ordinal += 1

    def _resources(self):
        self.resources = []
        if self.off_resources == self.off_resident or not self.off_resources:
            return
        table = off = self.ne + self.off_resources
        shift = self.u16(off)
        off += 2

        def name(value, types=None):
            if value & 0x8000:
                value &= 0x7FFF
                return types.get(value, "#%d" % value) if types else value
            return self.pstr(table + value)

        while True:
            type_id = self.u16(off)
            if not type_id:
                break
            count = self.u16(off + 2)
            off += 8
            for _ in range(count):
                start, length, flags, rid = struct.unpack_from(
                    "<4H", self.data, off)
                off += 12
                if (start << shift) + (length << shift) > \
                        len(self.data) + (1 << shift):
                    self.problems.append("resource runs past end of file")
                self.resources.append({
                    "type": name(type_id, RES_TYPES), "name": name(rid),
                    "offset": start << shift, "size": length << shift,
                    "flags": flags})

    def _relocations(self):
        self.imports = collections.Counter()   # (module, ordinal or name)
        self.osfixups = collections.Counter()
        names = self.ne + self.off_impnames
        for seg in self.segments:
            if not seg["flags"] & 0x100 or not seg["offset"]:
                continue
            off = seg["offset"]
            if seg["flags"] & 0x08:
                # Iterated data is stored as (repeat, size, bytes) records.
                pos, end = off, off + seg["length"]
                while pos < end:
                    pos += 4 + self.u16(pos + 2)
                off = pos
            else:
                off += seg["length"]
            if off + 2 > len(self.data):
                self.problems.append("relocations of segment %d missing"
                                     % seg["index"])
                continue
            count = self.u16(off)
            off += 2
            if off + 8 * count > len(self.data):
                self.problems.append("relocations of segment %d truncated"
                                     % seg["index"])
                continue
            for i in range(count):
                src, flags, _where, a, b = struct.unpack_from(
                    "<BBHHH", self.data, off + 8 * i)
                kind = flags & 3
                label = ("internal", "import-ordinal", "import-name",
                         "osfixup")[kind]
                seg["relocs"][label] += 1
                seg["relocs"][RELOC_SRC.get(src & 0x0F, "src%d" % src)] += 1
                if flags & 4:
                    seg["relocs"]["additive"] += 1
                if kind == 3:
                    self.osfixups[OSFIXUP.get(a, "#%d" % a)] += 1
                elif kind in (1, 2):
                    if not 1 <= a <= len(self.modules):
                        self.problems.append("import from module #%d, which "
                                             "does not exist" % a)
                        continue
                    target = b if kind == 1 else self.pstr(names + b)
                    self.imports[self.modules[a - 1].upper(), target] += 1

    # -- derived ------------------------------------------------------------

    def check(self):
        out = list(self.problems)
        if self.target_os != 2:
            out.append("target OS is %s"
                       % TARGET_OS.get(self.target_os, self.target_os))
        if self.flags & 0x2000:
            out.append("the linker marked the file as having errors")
        if not self.is_dll:
            if not 1 <= self.cs <= self.n_segments:
                out.append("entry point is not in a segment")
            elif self.segments[self.cs - 1]["flags"] & 1:
                out.append("entry point is in a data segment")
            elif self.ip >= self.segments[self.cs - 1]["length"]:
                out.append("entry point is past the end of its segment")
        return out

    def exports(self):
        names = {}
        for table in (self.nonresident, self.resident):
            for name, ordinal in table[1:]:
                names[ordinal] = name
        return names

    def version_text(self):
        v = self.win_version
        return "%d.%02d" % (v >> 8, v & 0xFF) if v else "unset"

    def as_dict(self):
        return {
            "path": self.path, "module": self.module_name,
            "description": self.description, "size": len(self.data),
            "dll": self.is_dll,
            "target_os": TARGET_OS.get(self.target_os, self.target_os),
            "windows_version": self.version_text(),
            "linker": "%d.%d" % self.linker,
            "flags": self.flag_names(), "other_flags": self.other_flag_names(),
            "entry": [self.cs, self.ip], "stack_pointer": [self.ss, self.sp],
            "heap": self.heap, "stack": self.stack, "autodata": self.autodata,
            "segments": [dict(s, relocs=dict(s["relocs"]),
                              flag_names=self.segment_flag_names(s["flags"]))
                         for s in self.segments],
            "modules": self.modules, "entries": self.entries,
            "exports": {str(k): v for k, v in sorted(self.exports().items())},
            "resources": self.resources,
            "imports": [{"module": m, "target": t, "relocations": n}
                        for (m, t), n in sorted_imports(self.imports)],
            "osfixups": dict(self.osfixups), "problems": self.check()}


def sorted_imports(counter):
    return sorted(counter.items(),
                  key=lambda kv: (kv[0][0], isinstance(kv[0][1], str),
                                  kv[0][1]))


# -- ordinal names ----------------------------------------------------------

class NameBook:
    """Ordinal -> name, learned from import libraries and NE libraries."""

    def __init__(self):
        self.names = {}

    def add(self, path):
        if os.path.isdir(path):
            for entry in sorted(os.listdir(path)):
                full = os.path.join(path, entry)
                if os.path.isfile(full):
                    self.add(full)
            return
        with open(path, "rb") as f:
            data = f.read()
        if data[:1] == b"\xF0":
            self._library(data)
        elif data[:2] == b"MZ":
            try:
                ne = NEFile(path)
            except NotNE:
                return
            if ne.is_dll:
                for ordinal, name in ne.exports().items():
                    self.names.setdefault((ne.module_name.upper(), ordinal),
                                          name)

    def _library(self, data):
        """OMF library: import definitions are COMENT records of class A0."""
        page = struct.unpack_from("<H", data, 1)[0] + 3
        off = 0
        while off + 3 <= len(data):
            kind, length = struct.unpack_from("<BH", data, off)
            if kind == 0xF1:                   # end of the object modules
                break
            body = data[off + 3:off + 2 + length]
            off += 3 + length
            if kind in (0x8A, 0x8B):           # end of module: next page
                off = (off + page - 1) // page * page
            if kind != 0x88 or len(body) < 5 or body[1] != 0xA0 \
                    or body[2] != 1:
                continue
            by_ordinal, pos = body[3], 4
            n = body[pos]
            internal = body[pos + 1:pos + 1 + n].decode("latin-1")
            pos += 1 + n
            n = body[pos]
            module = body[pos + 1:pos + 1 + n].decode("latin-1").upper()
            pos += 1 + n
            if by_ordinal and pos + 2 <= len(body):
                ordinal = struct.unpack_from("<H", body, pos)[0]
                self.names.setdefault((module, ordinal), internal)

    def label(self, module, target):
        if isinstance(target, str):
            return target
        return self.names.get((module, target), "")


# -- output -----------------------------------------------------------------

def dump(ne, book, out):
    def p(text=""):
        print(text, file=out)

    p("%s" % ne.path)
    p("  module         %s%s" % (ne.module_name,
                                 "  (%s)" % ne.description
                                 if ne.description else ""))
    p("  kind           %s, %d bytes" % ("library" if ne.is_dll else "program",
                                         len(ne.data)))
    p("  target         %s %s" % (TARGET_OS.get(ne.target_os, ne.target_os),
                                  ne.version_text()))
    p("  linker         %d.%d" % ne.linker)
    p("  flags          %04X %s" % (ne.flags, " ".join(ne.flag_names())))
    p("  other flags    %02X %s" % (ne.other_flags,
                                    " ".join(ne.other_flag_names())))
    p("  entry CS:IP    %d:%04X" % (ne.cs, ne.ip))
    p("  stack SS:SP    %d:%04X" % (ne.ss, ne.sp))
    p("  heap / stack   %d / %d bytes" % (ne.heap, ne.stack))
    p("  auto data      segment %d" % ne.autodata)
    p("  alignment      %d bytes" % (1 << ne.shift))
    if ne.fastload[1]:
        p("  fast-load area %06X, %d bytes" % ne.fastload)

    p("\nSegments (%d)" % len(ne.segments))
    p("   #  offset  length  alloc  flags")
    for s in ne.segments:
        p("  %2d  %06X  %5X  %5X  %04X %s" % (
            s["index"], s["offset"], s["length"], s["minalloc"], s["flags"],
            " ".join(ne.segment_flag_names(s["flags"]))))
        if s["relocs"]:
            p("      relocations: " + ", ".join(
                "%s %d" % kv for kv in sorted(s["relocs"].items())))

    p("\nModule references (%d)" % len(ne.modules))
    for i, m in enumerate(ne.modules, 1):
        p("  %2d  %s" % (i, m))

    names = ne.exports()
    p("\nEntry table (%d)" % len(ne.entries))
    for e in ne.entries:
        p("  @%-4d %-9s %2d:%04X  %s%s%s" % (
            e["ordinal"],
            "constant" if e["constant"] else
            "movable" if e["movable"] else "fixed",
            e["segment"], e["offset"],
            names.get(e["ordinal"], "-"),
            "" if e["exported"] else "  (not exported)",
            "  %d parameter words" % e["params"] if e["params"] else ""))

    for title, table in (("Resident names", ne.resident),
                         ("Nonresident names", ne.nonresident)):
        p("\n%s (%d)" % (title, max(0, len(table) - 1)))
        for name, ordinal in table[1:]:
            p("  @%-4d %s" % (ordinal, name))

    p("\nResources (%d)" % len(ne.resources))
    for r in ne.resources:
        p("  %-13s %-24s %7d bytes at %06X  flags %04X" % (
            r["type"], r["name"], r["size"], r["offset"], r["flags"]))

    p("\nImports (%d)" % len(ne.imports))
    for (module, target), n in sorted_imports(ne.imports):
        name = book.label(module, target)
        p("  %-24s %-28s %d relocation%s" % (
            "%s.%s" % (module, target),
            name if name != target else "(by name)", n, "" if n == 1 else "s"))
    if ne.osfixups:
        p("\nFloating point fixups: " + ", ".join(
            "%s %d" % kv for kv in sorted(ne.osfixups.items())))
    problems = ne.check()
    p("\nCheck: " + ("ok" if not problems else "; ".join(problems)))
    p()


def walk(paths):
    """Every file named, and every file below a folder named, in order."""
    for path in paths:
        if os.path.isdir(path):
            for root, dirs, files in os.walk(path):
                dirs.sort()
                for name in sorted(files):
                    yield os.path.join(root, name), False
        else:
            yield path, True


def summary(top, lib_dir, book, out):
    use = collections.defaultdict(lambda: (set(), set()))
    modules = collections.defaultdict(set)
    apps, libs, count = set(), set(), 0
    for path, _ in walk([top]):
        try:
            ne = NEFile(path)
        except NotNE as err:
            if isinstance(err, DamagedNE):
                print("%s: %s" % (path, err), file=sys.stderr)
            continue
        count += 1
        parts = os.path.relpath(path, top).split(os.sep)
        unit = parts[0] if len(parts) > 1 else os.path.splitext(parts[0])[0]
        is_lib = len(parts) > 1 and unit.upper() == lib_dir.upper()
        if is_lib:
            unit = parts[-1]
        (libs if is_lib else apps).add(unit)
        for key in ne.imports:
            use[key][is_lib].add(unit)
            if not is_lib:
                modules[key[0]].add(key[1])
        if ne.is_dll:
            for ordinal, name in ne.exports().items():
                book.names.setdefault((ne.module_name.upper(), ordinal), name)

    def p(text=""):
        print(text, file=out)

    p("Imports of %d NE files: %d apps, %d system libraries"
      % (count, len(apps), len(libs)))
    p()
    p("Apps:             " + " ".join(sorted(apps)))
    p("System libraries: " + " ".join(sorted(libs)))
    p()
    p("Different APIs used by the apps, by module")
    for module, targets in sorted(modules.items(),
                                  key=lambda kv: (-len(kv[1]), kv[0])):
        p("  %-10s %4d" % (module, len(targets)))
    p("  %-10s %4d" % ("total", sum(map(len, modules.values()))))
    p()
    p("Each line: module.ordinal, name, apps using it, system libraries "
      "using it, and which.")
    p("Names come from import libraries and export tables; \"-\" means "
      "unknown.")
    p()
    order = sorted(use.items(), key=lambda kv: (
        -len(kv[1][0]), -len(kv[1][1]), kv[0][0],
        isinstance(kv[0][1], str), kv[0][1]))
    for (module, target), (by_apps, by_libs) in order:
        who = " ".join(sorted(by_apps))
        if by_libs:
            who += "%s[%s]" % (" " if who else "", " ".join(sorted(by_libs)))
        p("%-22s %-28s %3d %3d  %s" % (
            "%s.%s" % (module, target), book.label(module, target) or "-",
            len(by_apps), len(by_libs), who))


def main():
    ap = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    mode = ap.add_mutually_exclusive_group()
    mode.add_argument("--brief", action="store_true")
    mode.add_argument("--check", action="store_true")
    mode.add_argument("--json", action="store_true")
    mode.add_argument("--imports-summary", metavar="DIR")
    ap.add_argument("--names", action="append", default=[], metavar="PATH")
    ap.add_argument("--lib-dir", default="SYSTEM", metavar="NAME")
    ap.add_argument("-o", dest="output", metavar="FILE")
    ap.add_argument("files", nargs="*")
    args = ap.parse_args()
    if not args.files and not args.imports_summary:
        ap.error("no files given")

    book = NameBook()
    for path in args.names:
        book.add(path)
    out = open(args.output, "w", encoding="utf-8") if args.output \
        else sys.stdout
    status = 0
    try:
        if args.imports_summary:
            summary(args.imports_summary, args.lib_dir, book, out)
            return 0
        dicts = []
        for path, named in walk(args.files):
            try:
                ne = NEFile(path)
            except NotNE as err:
                if named or isinstance(err, DamagedNE):
                    print("%s: %s" % (path, err), file=sys.stderr)
                    status = 1
                continue
            if args.json:
                dicts.append(ne.as_dict())
            elif args.brief or args.check:
                problems = ne.check()
                status |= bool(problems)
                print("%-44s %-9s %s %-8s %s %7d  %s" % (
                    path, ne.module_name, "DLL" if ne.is_dll else "EXE",
                    TARGET_OS.get(ne.target_os, ne.target_os),
                    ne.version_text(), len(ne.data),
                    "; ".join(problems) if problems else "ok"), file=out)
            else:
                dump(ne, book, out)
        if args.json:
            json.dump(dicts[0] if len(dicts) == 1 else dicts, out, indent=1)
            print(file=out)
        return status if args.check or not (args.brief or args.json) else 0
    finally:
        if out is not sys.stdout:
            out.close()


if __name__ == "__main__":
    try:
        sys.exit(main())
    except BrokenPipeError:
        sys.exit(1)
