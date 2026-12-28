#!/bin/bash
# run_all.sh - builds and runs everything: unit tests, smoke test, scenario scripts, making of apps.
#
#   tests/run_all.sh [--build DIR] [--out DIR] [--no-build]
#
# DIR defaults to build/ and local/test-out/ of the project. The unit tests run together, then the smoke test,
# the scripts and the apps side by side, so the whole run takes about a minute. Exit status 0 when all is well.
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BUILD=$ROOT/build
OUT=$ROOT/local/test-out
MAKE=1
while [ $# -gt 0 ]; do
    case $1 in
        --build) BUILD=$2; shift 2 ;;
        --out) OUT=$2; shift 2 ;;
        --no-build) MAKE=0; shift ;;
        *) sed -n '2,8p' "$0"; exit 2 ;;
    esac
done
UNIT="cpu_test dos_test ne_test ext_test gdi_test text_test controls_test user_api_test tasks_test shell_commdlg_test theme_sheet"
# mm_test mostly waits for sounds to end, so its parts run side by side, each with a C: drive of its own.
for part in mmio timer wave sound mciwave seq task midi misc exit ext; do UNIT="$UNIT mm_test.$part"; done
export MACWIN3_NOSOUND=1
# The scripts wait more than they compute, so there can be one per processor core. MACWIN3_JOBS sets another number.
JOBS=$(sysctl -n hw.ncpu)
[ "$JOBS" -gt 10 ] && JOBS=10
JOBS=${MACWIN3_JOBS:-$JOBS}

if [ $MAKE = 1 ]; then
    [ -f "$BUILD/build.ninja" ] || cmake -S "$ROOT" -B "$BUILD" -G Ninja >/dev/null || exit 1
    ninja -C "$BUILD" macwin3 tests | tail -3
    [ "${PIPESTATUS[0]}" = 0 ] || { echo "the build failed"; exit 1; }
else
    # Results of older programs say nothing about the source. A test is only linked again when something it uses
    # has changed, so the time of the last build counts, not that of each program.
    for t in macwin3 $UNIT; do [ -x "$BUILD/${t%%.*}" ] || STALE=1; done
    [ -n "$(find "$ROOT/src" "$ROOT/tests" "$ROOT/CMakeLists.txt" -newer "$BUILD/.ninja_log" \
        \( -name '*.cpp' -o -name '*.mm' -o -name '*.h' -o -name '*.spec' -o -name CMakeLists.txt \) -print -quit)" ] && STALE=1
    [ -z "${STALE:-}" ] || { echo "the programs in $BUILD are missing or older than the source; run: ninja -C $BUILD macwin3 tests"; exit 1; }
fi
rm -rf "$OUT/unit"
mkdir -p "$OUT/unit"
START=$(date +%s)

# unit NAME: runs one unit test in a folder of its own; the project folder is the current directory because
# some of them look for local/apps.
unit() {
    local dir=$OUT/unit/$1 arg=() rc
    mkdir -p "$dir"
    case $1 in
        gdi_test|text_test|theme_sheet) arg=("$dir") ;;
        controls_test) arg=(--container "$dir") ;;
        mm_test.*) arg=("${1#mm_test.}" "$dir") ;;
    esac
    cd "$ROOT" && "$BUILD/${1%%.*}" ${arg[@]+"${arg[@]}"} > "$OUT/unit/$1.txt" 2>&1
    rc=$?
    echo $rc > "$dir/exit"
}
for t in $UNIT; do unit "$t" & done
wait
BAD=0
for t in $UNIT; do
    rc=$(cat "$OUT/unit/$t/exit" 2>/dev/null || echo none)
    if [ "$rc" = 0 ]; then printf '%-20s ok    %s\n' "$t" "$(grep -E 'checks|cases|passed' "$OUT/unit/$t.txt" | tail -1)"
    else
        BAD=1
        printf '%-20s FAIL  exit code %s, see %s\n' "$t" "$rc" "$OUT/unit/$t.txt"
        grep -E '^ *(FAIL|! fault)' "$OUT/unit/$t.txt" | head -5
    fi
done

python3 "$ROOT/tests/smoke.py" --bin "$BUILD/macwin3" --out "$OUT/smoke" --jobs 4 > "$OUT/smoke.txt" 2>&1 & SMOKE=$!
python3 "$ROOT/tests/run_scripts.py" --bin "$BUILD/macwin3" --out "$OUT/scripts" --jobs "$JOBS" > "$OUT/scripts.txt" 2>&1 & SCRIPTS=$!
python3 "$ROOT/tests/packaging_test.py" --bin "$BUILD/macwin3" --out "$OUT/packaging" --jobs 4 --ctest "$BUILD" > "$OUT/packaging.txt" 2>&1 & PACKAGING=$!
wait $SMOKE || BAD=1
wait $SCRIPTS || BAD=1
wait $PACKAGING || BAD=1
for part in smoke scripts packaging; do
    echo "== $part"
    if [ $part = smoke ]; then grep -vE '^[A-Z0-9]+ +ok ' "$OUT/smoke.txt"; else grep -vE '^[^ ]+ +ok ' "$OUT/$part.txt"; fi
done
echo "$(( $(date +%s) - START )) seconds; $([ $BAD = 0 ] && echo "everything passed" || echo "something FAILED"), output in $OUT"
exit $BAD
