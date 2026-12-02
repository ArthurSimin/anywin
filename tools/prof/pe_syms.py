#!/usr/bin/env python3
"""Give the PE code inside an anywin-relinked ELF function symbols, for perf.

The relinked ELF carries the exe and its DLLs as raw sections (.aw_hdr/.aw_sN for the exe,
.aw_mK_hdr/.aw_mK_sN for DLL K) with no symbols. This script finds which PE file each module
came from (by matching its headers), collects function names from, in order of preference:
  1. the PDB next to it (llvm-pdbutil: public symbols, mangled, then procedure symbols),
  2. its export table,
  3. its .pdata function table (unnamed functions become <module>+0x<rva>),
and writes a copy of the ELF with those symbols added (objcopy). The copy is meant for
`perf report --symfs`: the binary that is run stays untouched.

usage: pe_syms.py RELINKED_ELF OUT_ELF [PE_DIR ...]   (PE_DIR defaults to the ELF's folder)
"""
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile


def elf_sections(data):
    shoff, = struct.unpack_from('<Q', data, 0x28)
    shentsize, shnum, shstrndx = struct.unpack_from('<HHH', data, 0x3a)
    secs = []
    for i in range(shnum):
        o = shoff + i * shentsize
        name, typ, flags, addr, off, size = struct.unpack_from('<IIQQQQ', data, o)
        secs.append([name, typ, flags, addr, off, size])
    stroff = secs[shstrndx][4]
    out = []
    for name, typ, flags, addr, off, size in secs:
        end = data.index(b'\0', stroff + name)
        out.append((data[stroff + name:end].decode(), typ, flags, addr, off, size))
    return out


class PE:
    def __init__(self, path, data=None):
        self.path = path
        d = data if data is not None else open(path, 'rb').read()
        self.d = d
        pe = struct.unpack_from('<I', d, 0x3c)[0]
        if d[pe:pe + 4] != b'PE\0\0':
            raise ValueError('not PE')
        self.nsec, self.stamp = struct.unpack_from('<HI', d, pe + 6)
        optsz, = struct.unpack_from('<H', d, pe + 20)
        opt = pe + 24
        self.entry, = struct.unpack_from('<I', d, opt + 16)
        self.size_of_image, = struct.unpack_from('<I', d, opt + 56)
        nrva, = struct.unpack_from('<I', d, opt + 108)
        self.dd = [struct.unpack_from('<II', d, opt + 112 + 8 * i) for i in range(min(nrva, 16))]
        self.secs = []
        so = opt + optsz
        for i in range(self.nsec):
            name = d[so + 40 * i:so + 40 * i + 8].rstrip(b'\0').decode('latin1')
            vsize, va, rawsz, rawoff = struct.unpack_from('<IIII', d, so + 40 * i + 8)
            self.secs.append((name, va, vsize, rawoff, rawsz))

    def key(self):
        return (self.stamp, self.size_of_image, self.nsec, self.entry)

    def off(self, rva):
        for name, va, vsize, rawoff, rawsz in self.secs:
            if va <= rva < va + max(vsize, rawsz):
                if rva - va >= rawsz:
                    return None
                return rawoff + rva - va
        return None

    def cstr(self, rva):
        o = self.off(rva)
        if o is None:
            return None
        e = self.d.index(b'\0', o)
        return self.d[o:e].decode('latin1')

    def exports(self):
        if len(self.dd) < 1 or not self.dd[0][1]:
            return []
        rva, size = self.dd[0]
        o = self.off(rva)
        if o is None:
            return []
        nfun, nnames, afun, anames, aords = struct.unpack_from('<IIIII', self.d, o + 20)
        fo, no, oo = self.off(afun), self.off(anames), self.off(aords)
        out = []
        for i in range(nnames):
            nrva, = struct.unpack_from('<I', self.d, no + 4 * i)
            ordi, = struct.unpack_from('<H', self.d, oo + 2 * i)
            frva, = struct.unpack_from('<I', self.d, fo + 4 * ordi)
            if rva <= frva < rva + size:  # forwarder
                continue
            out.append((frva, self.cstr(nrva)))
        return out

    def pdata(self):
        if len(self.dd) < 4 or not self.dd[3][1]:
            return []
        rva, size = self.dd[3]
        o = self.off(rva)
        out = []
        for i in range(size // 12):
            b, e, u = struct.unpack_from('<III', self.d, o + 12 * i)
            if b and e > b:
                out.append((b, e, u))
        return out


def pdb_symbols(pdb, pe):
    """(rva, name, size, prio) from a PDB; publics (mangled, prio 0) and procedures (prio 1)."""
    out = []
    sec_va = [s[1] for s in pe.secs]

    def rva_of(seg, off):
        if 1 <= seg <= len(sec_va):
            return sec_va[seg - 1] + off
        return None

    try:
        txt = subprocess.run(['llvm-pdbutil', 'dump', '--publics', pdb], capture_output=True,
                             text=True, errors='replace').stdout
        for m in re.finditer(r"S_PUB32 \[size = \d+\] `([^`]*)`\s*\n\s*flags = ([^,]*(?:, [a-z ]+)*), addr = (\d+):(\d+)", txt):
            if 'function' in m.group(2):
                r = rva_of(int(m.group(3)), int(m.group(4)))
                if r is not None:
                    out.append((r, m.group(1), 0, 0))
        txt = subprocess.run(['llvm-pdbutil', 'dump', '--symbols', pdb], capture_output=True,
                             text=True, errors='replace').stdout
        for m in re.finditer(r"S_[GL]PROC32 \[size = \d+\] `([^`]*)`\s*\n\s*parent = \d+, end = \d+, addr = (\d+):(\d+), code size = (\d+)", txt):
            r = rva_of(int(m.group(2)), int(m.group(3)))
            if r is not None:
                out.append((r, m.group(1), int(m.group(4)), 1))
    except FileNotFoundError:
        print('pe_syms: llvm-pdbutil not found, PDBs ignored', file=sys.stderr)
    return out


def sanitize(name):
    # objcopy --add-symbol splits at the first '='; keep names to one token
    return re.sub(r'[\s=]', '_', name)


def main():
    if len(sys.argv) < 3:
        print(__doc__, file=sys.stderr)
        sys.exit(2)
    elf, outp = sys.argv[1], sys.argv[2]
    dirs = sys.argv[3:] or [os.path.dirname(os.path.abspath(elf))]
    data = open(elf, 'rb').read()
    secs = elf_sections(data)

    cands = {}
    for d in dirs:
        for fn in os.listdir(d):
            if fn.lower().endswith(('.exe', '.dll')):
                try:
                    pe = PE(os.path.join(d, fn))
                except Exception:
                    continue
                cands.setdefault(pe.key(), pe)

    # modules: header section -> base, matching PE file; code sections for placing symbols
    mods = []
    for name, typ, flags, addr, off, size in secs:
        m = re.fullmatch(r'\.aw(?:_m(\d+))?_hdr', name)
        if not m:
            continue
        try:
            hdr = PE(None, data[off:off + size] + b'\0' * 0x1000)
        except Exception:
            continue
        pe = cands.get(hdr.key())
        if pe is None:
            print(f'pe_syms: no PE file matches module {name}', file=sys.stderr)
            continue
        mods.append((m.group(1) or '', addr, pe))

    textsecs = [(n, a, s) for n, t, f, a, o, s in secs if f & 4 and s]  # SHF_EXECINSTR

    def place(addr):
        for n, a, s in textsecs:
            if a <= addr < a + s:
                return n, addr - a
        return None

    lines = []
    total = 0
    for idx, base, pe in mods:
        modname = os.path.splitext(os.path.basename(pe.path))[0]
        names = {}  # rva -> (prio, name)

        def put(rva, nm, prio):
            if nm and (rva not in names or prio < names[rva][0]):
                names[rva] = (prio, nm)

        pdb = os.path.splitext(pe.path)[0] + '.pdb'
        if os.path.exists(pdb):
            for rva, nm, sz, prio in pdb_symbols(pdb, pe):
                put(rva, nm if nm.startswith('_Z') else f'{modname}!{nm}', prio)
        for rva, nm in pe.exports():
            put(rva, f'{modname}!{nm}', 2)
        for b, e, u in pe.pdata():
            put(b, f'{modname}+0x{b:x}', 3)
        n = 0
        for rva, (prio, nm) in names.items():
            pl = place(base + rva)
            if not pl:
                continue
            sec, off = pl
            nm = sanitize(nm)
            nm = nm.replace('\\', '\\\\').replace('"', '\\"')
            lines.append(f'--add-symbol "{nm}={sec}:0x{off:x},function,local"')
            n += 1
        total += n
        print(f'pe_syms: {modname:24s} base 0x{base:x}  {n} symbols'
              f'{" (pdb)" if os.path.exists(pdb) else ""}', file=sys.stderr)

    with tempfile.TemporaryDirectory() as td:
        rsp = os.path.join(td, 'syms.rsp')
        with open(rsp, 'w') as f:
            f.write('\n'.join(lines) + '\n')
        tmp = outp + '.tmp'
        r = subprocess.run(['objcopy', f'@{rsp}', elf, tmp])
        if r.returncode:
            sys.exit('pe_syms: objcopy failed')
        os.replace(tmp, outp)
    print(f'pe_syms: {total} symbols -> {outp}', file=sys.stderr)


if __name__ == '__main__':
    main()
