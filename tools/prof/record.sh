#!/bin/sh
# Profile an anywin-relinked program with perf while it is used normally.
#
#   tools/prof/record.sh [-n NAME] [-F HZ] [-m MAXSIZE] PROGRAM [ARGS...]
#
# Writes build/prof/NAME/ (NAME defaults to a timestamp):
#   perf.data   cycles samples with LBR call stacks, zstd-compressed, capped at MAXSIZE (300M)
#   calls.txt   call counts per runtime function (if the program was relinked with --count-calls)
#   run.log     the program's stdout/stderr
#   info.txt    command, kernel, perf settings
#   symfs/...   a copy of the program with names for its PE code (tools/prof/pe_syms.py), so
#               the profile stays readable after the program is relinked; perf's own binary
#               cache (~/.debug) is not used
# Read it with tools/prof/report.sh build/prof/NAME.
# The program runs from its own folder (relative data paths keep working).
#
# Kernel time (syscalls, futex, GPU driver ioctls) is only sampled when
# /proc/sys/kernel/perf_event_paranoid <= 1; at 2 only user time is recorded.
set -e
root=$(cd "$(dirname "$0")/../.." && pwd)
name=$(date +%Y%m%d-%H%M%S)
freq=300
maxsize=300M
while [ $# -gt 0 ]; do
    case "$1" in
    -n) name=$2; shift 2 ;;
    -F) freq=$2; shift 2 ;;
    -m) maxsize=$2; shift 2 ;;
    *) break ;;
    esac
done
[ $# -ge 1 ] || { sed -n '2,15p' "$0"; exit 2; }
prog=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
shift
out=$root/build/prof/$name
mkdir -p "$out"

paranoid=$(cat /proc/sys/kernel/perf_event_paranoid)
# best mode that works here: kernel+user with LBR call stacks (paranoid <= 1), user-only with
# LBR call stacks (no frame pointers needed: the PE code has none), user-only without stacks
ev="" cg=""
for mode in "cycles|lbr" "cycles:u --user-callchains|lbr" "cycles:u|"; do
    e="-e ${mode%|*}" c=${mode#*|}
    [ -n "$c" ] && c="--call-graph $c"
    if perf record $e $c -F "$freq" -o /dev/null -- true >/dev/null 2>&1; then
        ev=$e cg=$c
        break
    fi
done
[ -n "$ev" ] || { echo "perf record does not work here" >&2; exit 1; }
case "$ev" in *:u*)
    echo "note: perf_event_paranoid=$paranoid, recording user time only" \
         "(for kernel time too: sudo sysctl kernel.perf_event_paranoid=1)" >&2 ;;
esac

{
    echo "program: $prog $*"
    echo "date:    $(date -Is)"
    echo "kernel:  $(uname -r)  paranoid=$paranoid"
    echo "perf:    $ev $cg -F $freq -z --max-size=$maxsize"
} >"$out/info.txt"

cd "$(dirname "$prog")"
echo "profiling -> $out   (quit the program normally to finish)" >&2
set +e
ANYWIN_CALLS_OUT="$out/calls.txt" perf record $ev $cg -F "$freq" -z --max-size="$maxsize" --no-buildid-cache \
    -o "$out/perf.data" -- "$prog" "$@" >"$out/run.log" 2>&1
rc=$?
set -e
echo "exit code: $rc" >>"$out/info.txt"
mkdir -p "$out/symfs$(dirname "$prog")"
python3 -I "$root/tools/prof/pe_syms.py" "$prog" "$out/symfs$prog" 2>/dev/null ||
    echo "warning: pe_syms.py failed; run tools/prof/report.sh before relinking" >&2
du -sh "$out" >&2
ls -la "$out" >&2
