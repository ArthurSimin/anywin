#!/bin/sh
# Report a profile taken with tools/prof/record.sh, with names for the PE code.
#   tools/prof/report.sh build/prof/NAME [perf report args...]
# Uses build/prof/NAME/symfs/<path of the program> (the program plus PE symbols, made by
# record.sh; made here from the current program if missing), then runs perf report --symfs.
set -e
here=$(cd "$(dirname "$0")" && pwd)
dir=$(cd "$1" && pwd); shift
prog=$(sed -n 's/^program: \([^ ]*\).*/\1/p' "$dir/info.txt")
sym=$dir/symfs$prog
if [ ! -f "$sym" ]; then  # normally made by record.sh right after the run
    mkdir -p "$(dirname "$sym")"
    python3 -I "$here/pe_syms.py" "$prog" "$sym" >&2
fi
exec perf report -i "$dir/perf.data" --symfs "$dir/symfs" "$@"
