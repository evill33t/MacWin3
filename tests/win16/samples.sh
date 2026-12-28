#!/bin/bash
# samples.sh - compiles the small programs that imitate typical third-party software of the Windows 3.x time.
#
#   tests/win16/samples.sh [NAME...]      default: every folder with a MAKE.BAT
#
# The compiler is the one tools/build_testapps.sh unpacked to local/build. A folder's MAKE.BAT holds its compiler
# commands (names of up to 7 letters), art.py (optional) writes its bitmaps. Programs and libraries land in local/apps/T_<NAME>/.
set -u
set -o pipefail
DIR=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
. "$DIR/../../tools/build_testapps.sh"
[ -f "$W/DEV/TOOLS/CL.EXE" ] || die "no compiler in $W, run tools/build_testapps.sh first"

build() {
    local name=$1 up dir=$BUILD/samples/$1 f
    up=$(tr a-z A-Z <<< "$name")
    rm -rf "$dir"
    mkdir -p "$dir"
    # DOS tools want DOS line ends.
    for f in "$DIR/$name"/*.{c,h,rc,def,dlg}; do [ -f "$f" ] && sed 's/$/\r/' "$f" > "$dir/$(basename "$f")"; done
    [ -f "$DIR/$name/art.py" ] && { python3 "$DIR/$name/art.py" "$dir" || return 1; }
    dos "T$up" "samples/$name" < "$DIR/$name/MAKE.BAT"
    if grep -iE '(error|warning) [A-Z]*[0-9]+|RC *: *(error|warning|fatal)|unresolved' "$LOGS/T$up.TXT" || ! ls "$dir"/*.EXE > /dev/null 2>&1; then
        tail -40 "$LOGS/T$up.TXT"
        return 1
    fi
    for f in "$dir"/*.EXE "$dir"/*.DLL; do [ -f "$f" ] && take "T_$up" "$f"; done
    note "$name" "built"
}

[ $# -gt 0 ] || set -- $(cd "$DIR" && for f in */MAKE.BAT; do dirname "$f"; done)
bad=0
for s in "$@"; do build "$s" || { note "$s" "FAILED (see $LOGS)"; bad=1; }; done
exit $bad
