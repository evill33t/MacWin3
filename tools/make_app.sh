#!/bin/zsh
# Turns Windows 3.1 programs into Mac apps.
#
#   tools/make_app.sh PROGRAM.EXE [options of "macwin3 --make-app": -o DIR, --name NAME, --doc-types a,b, --program-only,
#                                --replace]
#   tools/make_app.sh --all FOLDER [-o DIR]      every program found in a folder, one app each
#
# Exit status 0 when all is well, also when --all skipped DOS programs and the like.
#
# Builds the runtime first when it is missing. MACWIN3 selects another runtime binary.
set -e
setopt extended_glob
script=${0:A}
root=${script:h:h}
usage() { sed -n '2,8s/^# \{0,1\}//p' "$script"; exit 64 }
(( $# )) || usage
[[ $1 == -h || $1 == --help ]] && usage

runtime=${MACWIN3:-$root/build/macwin3}
if [[ ! -x $runtime ]]; then
  [[ -n $MACWIN3 ]] && { print -u2 "make_app: $MACWIN3 is not an executable"; exit 1 }
  print "building the runtime ..."
  generator=()
  (( $+commands[ninja] )) && generator=(-G Ninja)
  cmake -S "$root" -B "$root/build" $generator -DCMAKE_BUILD_TYPE=Release >/dev/null
  cmake --build "$root/build" --target macwin3
fi

if [[ $1 == --all ]]; then
  [[ -d $2 ]] || usage
  folder=$2; shift 2
  failed=0 skipped=0 count=0
  for exe in $folder/*.(#i)exe(N) ; do
    code=0
    "$runtime" --make-app "$exe" --program-only "$@" || code=$?
    case $code in
      0) (( ++count )) ;;
      2) (( ++skipped )) ;;           # DOS and 32-bit programs, libraries: the bundler has said so
      64) exit 64 ;;                  # a mistake on the command line is the same for all
      <128->) exit $code ;;           # stopped with Ctrl+C
      *) (( ++failed )) ;;
    esac
  done
  print "$count apps made, $skipped files skipped${${failed:#0}:+, $failed failed}"
  exit $(( failed > 0 ))
fi

[[ -f $1 ]] || { print -u2 "make_app: no such file: $1"; exit 1 }
exec "$runtime" --make-app "$@"
