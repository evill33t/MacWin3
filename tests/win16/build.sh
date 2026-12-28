#!/bin/bash
# build.sh - compiles the Win16 programs of this folder with the period compiler that tools/build_testapps.sh
# unpacked to local/build (run that first). Results land in local/apps/<NAME>/.
#
#   tests/win16/build.sh [confdll] [conform]
set -u
set -o pipefail
ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)
. "$ROOT/tools/build_testapps.sh"
[ -f "$W/DEV/TOOLS/CL.EXE" ] || die "no compiler in $W, run tools/build_testapps.sh first"

stage_conform() {
    local src=$ROOT/tests/win16/conform dir=$BUILD/conform f n log objs= jobs=0
    mkdir -p "$dir"
    [ "$src/conform.h" -nt "$dir/conform.h" ] && rm -f "$dir"/*.OBJ
    python3 "$src/art.py" "$dir" || return 1
    # DOS tools want DOS line ends. Names of runs and files have at most eight characters.
    for f in conform.h conform.rc conform.def; do sed 's/$/\r/' "$src/$f" > "$dir/$f"; done
    # One emulator per changed module: the compiler waits most of the time.
    for f in "$src"/*.c; do
        n=$(basename "$f" .c)
        objs="$objs $n"
        # The copy tells the age; DOSBox gives an object file a new date when the linker opens it.
        [ -f "$dir/$n.OBJ" ] && [ "$dir/$n.c" -nt "$f" ] && continue
        sed 's/$/\r/' "$f" > "$dir/$n.c"
        rm -f "$dir/$n.OBJ"
        printf 'set cl=-nologo -c -AM -G2sw -W3 -Zp -Os\ncl %s.c\n' "$n" | dos "C${n:0:7}" conform &
        jobs=$((jobs + 1))
        [ $((jobs % 4)) = 0 ] && wait
    done
    wait
    # The command line of DOS is short, so LINK gets a response file.
    set -- $objs
    for n in $objs; do
        log=$LOGS/C${n:0:7}.TXT
        [ -f "$log" ] && grep -iE "error|warning" "$log" && rm -f "$dir/$n.OBJ"
        [ -f "$dir/$n.OBJ" ] || { rm -f "$dir/CONFORM.EXE"; return 1; }
    done
    {
        while [ $# -gt 1 ]; do printf '%s +\r\n' "$1"; shift; done
        printf '%s\r\n' "$1" 'conform.exe' 'conform.map /map /noe /nod /align:16' 'libw mlibcew shell toolhelp mmsystem ver lzexpand' 'conform.def'
    } > "$dir/conform.lnk"
    rm -f "$dir/CONFORM.EXE"
    printf '%s\n' 'link @conform.lnk' 'if errorlevel 1 goto end' 'rc -r conform.rc' 'rc -31 -k conform.res conform.exe' ':end' |
        dos CONFORM conform
    if grep -iE 'error|warning' "$LOGS/CONFORM.TXT" || [ ! -f "$dir/CONFORM.EXE" ]; then
        tail -40 "$LOGS/CONFORM.TXT"
        return 1
    fi
    take CONFORM "$dir/CONFORM.EXE"
}

stage_confdll() {
    local src=$ROOT/tests/win16/confdll dir=$BUILD/confdll f
    mkdir -p "$dir"
    rm -f "$dir"/*.{OBJ,DLL}
    for f in confdll.c confdll.rc confdll.def; do sed 's/$/\r/' "$src/$f" > "$dir/$f"; done
    printf '%s\n' 'set cl=-nologo -c -ALw -G2sw -W3 -Zp -Os' 'cl confdll.c' 'if errorlevel 1 goto end' \
        'link /noe /nod /align:16 confdll+libentry,confdll.dll,nul,libw ldllcew,confdll.def' 'if errorlevel 1 goto end' \
        'rc -r confdll.rc' 'rc -31 confdll.res confdll.dll' ':end' | dos CONFDLL confdll
    if grep -iE 'error|warning' "$LOGS/CONFDLL.TXT" || [ ! -f "$dir/CONFDLL.DLL" ]; then
        tail -40 "$LOGS/CONFDLL.TXT"
        return 1
    fi
    take CONFORM "$dir/CONFDLL.DLL"
}

for s in ${*:-confdll conform}; do
    "stage_$s" || { note "$s" "FAILED (see $LOGS)"; exit 1; }
done
