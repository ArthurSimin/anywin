#!/usr/bin/env python3
"""Split a tools/prof profile between the program, the anywin runtime and the rest.

  tools/prof/attribute.py build/prof/NAME [--time START,END] [--top N]

Each sample is charged by its call stack (LBR) to the closest frame inside the relinked ELF:
  anywin        the leaf is runtime code, or libc/kernel code the runtime called (its true cost)
  anywin->GL    GL driver work under a runtime opengl32 entry (driver cost the program asked for)
  program       the leaf is PE code (the exe and its DLLs)
  other         no ELF frame on the stack (driver/audio threads, kernel-only stacks)
Runtime frames are the ELF's own .text; PE frames are the .aw_* sections.
"""
import os
import re
import subprocess
import sys
from collections import Counter, defaultdict


def main():
    args = sys.argv[1:]
    if not args:
        sys.exit(__doc__)
    d = os.path.abspath(args[0])
    timew = None
    top = 40
    i = 1
    while i < len(args):
        if args[i] == '--time':
            timew = args[i + 1]; i += 2
        elif args[i] == '--top':
            top = int(args[i + 1]); i += 2
        else:
            sys.exit(__doc__)
    info = open(os.path.join(d, 'info.txt')).read()
    prog = re.search(r'^program: (\S+)', info, re.M).group(1)
    elf = os.path.join(d, 'symfs') + prog
    # runtime text range
    out = subprocess.run(['readelf', '-SW', elf], capture_output=True, text=True).stdout
    rt = []
    for m in re.finditer(r'\]\s+(\.text|\.plt|\.init|\.fini)\s+PROGBITS\s+([0-9a-f]+)\s+[0-9a-f]+\s+([0-9a-f]+)', out):
        a = int(m.group(2), 16)
        rt.append((a, a + int(m.group(3), 16)))

    def is_rt(a):
        return any(lo <= a < hi for lo, hi in rt)

    cmd = ['perf', 'script', '-i', os.path.join(d, 'perf.data'), '--symfs', os.path.join(d, 'symfs'),
           '-F', 'comm,tid,ip,sym,dso', '--no-demangle']
    if timew:
        cmd += ['--time', timew]
    p = subprocess.Popen(cmd, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, errors='replace')

    cat = Counter()
    rt_incl = Counter()      # anywin cost by outermost runtime entry (incl. libc/kernel below)
    rt_self = Counter()      # anywin cost by the runtime function on/near the leaf
    rt_leafdso = defaultdict(Counter)
    gl_entry = Counter()
    prog_leaf = Counter()
    other = Counter()
    total = 0

    def flush(comm, frames):
        nonlocal total
        if not frames:
            return
        total += 1
        exe_idx = None
        for k, (a, s, dso) in enumerate(frames):
            if dso == prog:
                exe_idx = k
                break
        if exe_idx is None:
            leaf = frames[0]
            other[f'{comm}: {os.path.basename(leaf[2])}'] += 1
            cat['other'] += 1
            return
        a, s, dso = frames[exe_idx]
        if not is_rt(a):
            cat['program'] += 1
            if exe_idx == 0:
                prog_leaf[s] += 1
            return
        # runtime frame; outermost consecutive runtime frame = API entry
        j = exe_idx
        while j + 1 < len(frames) and frames[j + 1][2] == prog and is_rt(frames[j + 1][0]):
            j += 1
        entry = frames[j][1]
        below = [os.path.basename(f[2]) for f in frames[:exe_idx]]
        if any(re.search(r'gallium|libGL|nvidia|dri|libglapi|libvulkan|radeon|iris|libdrm', b) for b in below) \
                or entry.startswith('__aw_opengl32_') and below:
            cat['anywin->GL'] += 1
            gl_entry[entry] += 1
            return
        cat['anywin'] += 1
        rt_incl[entry] += 1
        rt_self[s] += 1
        rt_leafdso[entry][below[0] if below else 'self'] += 1

    comm, frames = None, []
    for line in p.stdout:
        if not line.strip():
            flush(comm, frames)
            frames = []
            continue
        if not line[0].isspace():
            flush(comm, frames)
            frames = []
            comm = line.split()[0]
            continue
        m = re.match(r'\s+([0-9a-f]+) (.*) \((.*)\)$', line.rstrip('\n'))
        if m:
            sym = re.sub(r'\+0x[0-9a-f]+$', '', m.group(2))
            frames.append((int(m.group(1), 16), sym, m.group(3)))
    flush(comm, frames)

    pct = lambda n: f'{100.0 * n / max(total, 1):6.2f}%'
    print(f'samples: {total}' + (f'  (time {timew})' if timew else ''))
    for k in ('program', 'anywin', 'anywin->GL', 'other'):
        print(f'  {k:12s} {pct(cat[k])}  ({cat[k]})')
    print(f'\n== anywin cost by API entry (inclusive of libc/kernel below it) ==')
    for s, n in rt_incl.most_common(top):
        leaves = ', '.join(f'{k} {100 * v // n}%' for k, v in rt_leafdso[s].most_common(3))
        print(f'  {pct(n)}  {s}    [{leaves}]')
    print(f'\n== anywin: runtime function nearest the leaf ==')
    for s, n in rt_self.most_common(top // 2):
        print(f'  {pct(n)}  {s}')
    print(f'\n== GL driver time by runtime GL entry ==')
    for s, n in gl_entry.most_common(15):
        print(f'  {pct(n)}  {s}')
    print(f'\n== other ==')
    for s, n in other.most_common(10):
        print(f'  {pct(n)}  {s}')
    print(f'\n== program leaf functions ==')
    for s, n in prog_leaf.most_common(15):
        print(f'  {pct(n)}  {s}')


if __name__ == '__main__':
    main()
