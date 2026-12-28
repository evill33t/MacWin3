#!/usr/bin/env python3
"""Turns the export lists in src/spec/*.spec into C++ tables.

    genspec.py OUTPUT          read every spec file and write the C++ include OUTPUT
    genspec.py --check [FILE]  validate the spec files (or only the given ones), write nothing

The module name is the upper-case file name: user.spec describes USER. One export per line, sorted by
ordinal; '#' starts a comment:

    <ordinal> <NAME> <conv> <ret> <args...>       conv: pascal cdecl register variable
    <ordinal> <NAME> equate <value>               value: 0..0xFFFF, or '-' when only known at run time

The include defines one table per module and the index g_specModules. It expects the including file to
declare the two structs first:

    struct SpecEntry { uint16_t ordinal; const char* name; uint8_t conv; uint8_t ret;
                       uint16_t argBytes; const char* args; int32_t equ; };
    struct SpecModule { const char* name; const SpecEntry* entries; int count; };

argBytes counts the listed arguments (for cdecl: the fixed ones). args holds one letter per argument,
see ARGS below. equ is the value of an equate, UNKNOWN_EQU for '-', and 0 for everything else.
"""
import argparse
import os
import re
import sys
from pathlib import Path
from typing import NamedTuple

CONVS = {"pascal": 0, "cdecl": 1, "register": 2, "equate": 3, "variable": 4}
RETS = {"void": 0, "word": 1, "sword": 2, "long": 3}
ARGS = {"word": ("w", 2), "sword": ("s", 2), "long": ("l", 4), "segptr": ("p", 4), "str": ("t", 4)}
UNKNOWN_EQU = -1

SPEC_DIR = Path(__file__).resolve().parent.parent / "src" / "spec"
NAME_RE = re.compile(r"[A-Z0-9_@$]+")


class Entry(NamedTuple):
    ordinal: int
    name: str
    conv: int
    ret: int
    arg_bytes: int
    args: str
    equ: int


def parse_number(token, limit):
    """Decimal or 0x number within 0..limit, or None."""
    if not re.fullmatch(r"\d+|0[xX][0-9a-fA-F]+", token):
        return None
    value = int(token, 16 if token[:2].lower() == "0x" else 10)
    return value if value <= limit else None


def parse_line(tokens, error):
    """Returns an Entry, or None after reporting what is wrong with the line."""
    if len(tokens) < 4:
        return error("expected <ordinal> <name> <conv> <ret or value>")
    ordinal = parse_number(tokens[0], 0xFFFF)
    if not ordinal:
        return error(f"bad ordinal '{tokens[0]}'")
    name, conv = tokens[1], tokens[2]
    if not NAME_RE.fullmatch(name):
        return error(f"bad export name '{name}' (names are upper-case)")
    if conv not in CONVS:
        return error(f"unknown calling convention '{conv}'")

    if conv == "equate":
        if len(tokens) != 4:
            return error("an equate takes exactly one value")
        value = UNKNOWN_EQU if tokens[3] == "-" else parse_number(tokens[3], 0xFFFF)
        if value is None:
            return error(f"bad equate value '{tokens[3]}'")
        return Entry(ordinal, name, CONVS[conv], RETS["word"], 0, "", value)

    if tokens[3] not in RETS:
        return error(f"unknown return type '{tokens[3]}'")
    unknown = [t for t in tokens[4:] if t not in ARGS]
    if unknown:
        return error("unknown argument type " + ", ".join(f"'{t}'" for t in unknown))
    if conv == "variable" and len(tokens) > 4:
        return error("a variable has no arguments")
    args = [ARGS[t] for t in tokens[4:]]
    return Entry(ordinal, name, CONVS[conv], RETS[tokens[3]],
                 sum(size for _, size in args), "".join(letter for letter, _ in args), 0)


def parse_file(path, errors):
    entries, by_ordinal, by_name = [], {}, {}
    try:
        text = path.read_text(encoding="utf-8")
    except (OSError, UnicodeDecodeError) as e:
        errors.append(f"{path}: {e}")
        return entries

    for number, line in enumerate(text.splitlines(), 1):
        def error(message, number=number):
            errors.append(f"{path}:{number}: {message}")

        tokens = line.partition("#")[0].split()
        if not tokens:
            continue
        entry = parse_line(tokens, error)
        if entry is None:
            continue
        if entry.ordinal in by_ordinal:
            error(f"ordinal {entry.ordinal} already used in line {by_ordinal[entry.ordinal]}")
        elif entries and entry.ordinal < entries[-1].ordinal:
            error(f"ordinal {entry.ordinal} is out of order after {entries[-1].ordinal}")
        if entry.name in by_name:
            error(f"name {entry.name} already used in line {by_name[entry.name]}")
        by_ordinal.setdefault(entry.ordinal, number)
        by_name.setdefault(entry.name, number)
        entries.append(entry)
    if not entries:
        errors.append(f"{path}: no exports")
    return entries


def load(paths):
    """Returns ({module name: entries}, [error messages])."""
    modules, errors = {}, []
    for path in sorted(paths, key=lambda p: p.stem.upper()):
        name = path.stem.upper()
        if not re.fullmatch(r"[A-Z0-9_]+", name):
            errors.append(f"{path}: file name is not usable as a module name")
        elif name in modules:
            errors.append(f"{path}: module {name} is described twice")
        else:
            modules[name] = parse_file(path, errors)
    return modules, errors


def generate(modules):
    out = ["// Generated by tools/genspec.py from src/spec/*.spec. Do not edit.", ""]
    for name, entries in modules.items():
        out.append(f"static const SpecEntry kSpec_{name}[] = {{")
        out += [f'    {{{e.ordinal}, "{e.name}", {e.conv}, {e.ret}, {e.arg_bytes}, "{e.args}", {e.equ}}},'
                for e in entries]
        out += ["};", ""]
    out.append("static const SpecModule g_specModules[] = {")
    out += [f'    {{"{name}", kSpec_{name}, {len(entries)}}},' for name, entries in modules.items()]
    out += ["};", ""]
    return "\n".join(out)


def main():
    parser = argparse.ArgumentParser(description="Generate C++ export tables from src/spec/*.spec.")
    parser.add_argument("output", nargs="?", type=Path, help="C++ include to write")
    parser.add_argument("--check", nargs="*", type=Path, metavar="FILE",
                        help="only validate; all spec files when none is given")
    options = parser.parse_args()
    if (options.output is None) == (options.check is None):
        parser.error("give either an output file or --check")

    paths = options.check or list(SPEC_DIR.glob("*.spec"))
    if not paths:
        print(f"genspec: no spec files in {SPEC_DIR}", file=sys.stderr)
        return 1
    modules, errors = load(paths)
    for message in errors:
        print(message, file=sys.stderr)
    if errors:
        print(f"genspec: {len(errors)} error(s)", file=sys.stderr)
        return 1

    if options.output is None:
        for name, entries in modules.items():
            print(f"{name:<9} {len(entries):4} exports")
        print(f"genspec: {len(modules)} modules, {sum(map(len, modules.values()))} exports, no errors")
        return 0

    # Write to a temporary name first so an interrupted run never leaves half a table behind.
    options.output.parent.mkdir(parents=True, exist_ok=True)
    partial = options.output.with_name(options.output.name + ".tmp")
    partial.write_text(generate(modules), encoding="utf-8")
    os.replace(partial, options.output)
    return 0


if __name__ == "__main__":
    sys.exit(main())
