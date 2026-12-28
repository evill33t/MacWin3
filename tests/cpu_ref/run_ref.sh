#!/bin/zsh
# Compares the interpreter with QEMU's 80486 on a random corpus.
#
#   run_ref.sh CPU_TEST [SEED] [COUNT]      run and compare (default seed 1, 50000 cases)
#   run_ref.sh CPU_TEST --golden            additionally store seed 1992 as golden.bin for cpu_test
#
# Needs nasm and qemu-system-i386. No window is opened; work files go to a temporary directory.
set -e
here=${0:A:h}
test=${1:A}
[[ -x $test ]] || { sed -n '2,7p' $0; exit 2 }
golden=0
if [[ $2 == --golden ]]; then golden=1; seed=1992; count=5000; else seed=${2:-1}; count=${3:-50000}; fi
work=$(mktemp -d "${TMPDIR:-/tmp}/cpuref.XXXXXX")
trap 'rm -rf $work' EXIT

nasm -f bin $here/refvm.asm -o $work/refvm.bin
$test --gen $seed $count $work/corpus.bin
# The kernel ends the emulator through isa-debug-exit (status 1); the alarm only guards against hangs.
perl -e 'alarm shift; exec @ARGV' 900 qemu-system-i386 -cpu 486 -m 512 -display none -nodefaults -no-reboot \
    -kernel $work/refvm.bin -initrd $work/corpus.bin -debugcon file:$work/results.bin \
    -device isa-debug-exit,iobase=0xf4 || [[ $? == 1 ]]
$test --check $seed $count $work/results.bin
if (( golden )); then
    $test --pack $seed $count $work/results.bin $here/golden.bin
    echo "golden.bin written"
fi
