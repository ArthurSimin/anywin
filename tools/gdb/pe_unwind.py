"""gdb support for anywin-relinked programs: unwinds through PE frames and names PE addresses.

The PE code inside a relinked ELF has no DWARF, so gdb stops a backtrace at the first PE frame.
This script registers a gdb unwinder that walks PE frames with the module's own x64 unwind
tables (.pdata/.xdata, read from the process: anywin maps each image with its headers at its
base), the same algorithm as runtime/seh.c (chained info, version 2, machine frames, leaf
functions, a call through a bad pointer). It also adds:

  pe-bt [N]        backtrace of the selected thread, PE frames shown as module+rva
  pe-bt-all [N]    pe-bt for every thread
  pe-addr ADDR     the module and rva of an address
  pe-bt-ctx CTX [N] backtrace from a Windows CONTEXT in memory (e.g. an exception's)

usage: gdb -x tools/gdb/pe_unwind.py ...   (or `source tools/gdb/pe_unwind.py` in a session)
"""
import struct

import gdb
from gdb.unwinder import Unwinder

REGS = ['rax', 'rcx', 'rdx', 'rbx', 'rsp', 'rbp', 'rsi', 'rdi',
        'r8', 'r9', 'r10', 'r11', 'r12', 'r13', 'r14', 'r15']
SAVED = ['rbx', 'rbp', 'rsi', 'rdi', 'r12', 'r13', 'r14', 'r15']
PE_LO, PE_HI = 0x10000000, 0x7f0000000000  # PE images live above the runtime ELF, below host libs
SCAN = 0x40000000                          # largest image searched for, from pc down


def _mem(addr, n):
    return bytes(gdb.selected_inferior().read_memory(addr, n))


def _u16(a):
    return struct.unpack('<H', _mem(a, 2))[0]


def _u32(a):
    return struct.unpack('<I', _mem(a, 4))[0]


def _u64(a):
    return struct.unpack('<Q', _mem(a, 8))[0]


class Module:
    def __init__(self, base):
        self.base = base
        pe = base + _u32(base + 0x3c)
        if _mem(pe, 4) != b'PE\0\0':
            raise ValueError
        opt = pe + 24
        self.size = _u32(opt + 56)
        dd = opt + 112
        exp_rva, _ = struct.unpack('<II', _mem(dd, 8))
        exc_rva, exc_sz = struct.unpack('<II', _mem(dd + 24, 8))
        self.name = '0x%x' % base
        if exp_rva:
            try:
                nrva = _u32(base + exp_rva + 12)
                raw = _mem(base + nrva, 128)
                self.name = raw.split(b'\0')[0].decode('latin-1') or self.name
            except gdb.MemoryError:
                pass
        n = exc_sz // 12
        self.pdata = []
        if exc_rva and n:
            raw = _mem(base + exc_rva, n * 12)
            self.pdata = [struct.unpack_from('<III', raw, 12 * i) for i in range(n)]

    def lookup(self, rva):
        lo, hi = 0, len(self.pdata)
        while lo < hi:
            mid = (lo + hi) // 2
            if self.pdata[mid][0] <= rva:
                lo = mid + 1
            else:
                hi = mid
        if not lo:
            return None
        rf = self.pdata[lo - 1]
        return rf if rva < rf[1] else None


_modules = []
_misses = set()


def module_of(pc):
    for m in _modules:
        if m.base <= pc < m.base + m.size:
            return m
    if not (PE_LO <= pc < PE_HI) or (pc >> 16) in _misses:
        return None
    a = pc & ~0xffff
    stop = max(PE_LO, pc - SCAN)
    while a >= stop:
        try:
            if _mem(a, 2) == b'MZ':
                m = Module(a)
                if a <= pc < a + m.size:
                    _modules.append(m)
                    return m
        except (gdb.MemoryError, ValueError, struct.error):
            pass
        a -= 0x10000
    _misses.add(pc >> 16)
    return None


def describe(pc):
    m = module_of(pc)
    if not m:
        return None
    return '%s+0x%x' % (m.name, pc - m.base)


def _decode(codes, i, version):
    s = codes[i]
    off, op, info = s & 0xff, (s >> 8) & 0xf, s >> 12
    if op == 0 or op == 3 or op == 10:
        return off, op, info, 0, 1
    if op == 1:
        if info == 0:
            return off, op, info, codes[i + 1] * 8, 2
        return off, op, info, codes[i + 1] | (codes[i + 2] << 16), 3
    if op == 2:
        return off, op, info, info * 8 + 8, 1
    if op in (4, 8):
        return off, op, info, codes[i + 1] * (8 if op == 4 else 16), 2
    if op in (5, 9):
        return off, op, info, codes[i + 1] | (codes[i + 2] << 16), 3
    if op == 6 and version == 2:
        return off, op, info, 0, 1
    raise ValueError('unwind code %d' % op)


def unwind(regs, pc, lookup_pc):
    """regs: dict of integer registers (rsp included). Returns the caller's regs and rip."""
    m = module_of(lookup_pc)
    if m is None:
        # a call through a pointer that is not code: the return address is on top of the stack
        if lookup_pc == pc and module_of(_u64(regs['rsp'])):
            return dict(regs, rsp=regs['rsp'] + 8), _u64(regs['rsp'])
        return None
    rf = m.lookup(lookup_pc - m.base)
    regs = dict(regs)
    if rf is None:
        rip = _u64(regs['rsp'])
        regs['rsp'] += 8
        return regs, rip
    machframe = False
    rip = None
    for _ in range(32):
        u = m.base + rf[2]
        hdr = _mem(u, 4)
        version, fl, prolog, count = hdr[0] & 7, hdr[0] >> 3, hdr[1], hdr[2]
        frreg, froff = hdr[3] & 0xf, hdr[3] >> 4
        codes = list(struct.unpack('<%dH' % (count + 3), _mem(u + 4, 2 * (count + 3))))
        begin = m.base + rf[0]
        in_prolog = begin <= lookup_pc < begin + prolog
        off = lookup_pc - begin
        if frreg:
            F = regs[REGS[frreg]] - froff * 16
        elif in_prolog:
            unexec, i = 0, 0
            while i < count:
                o, op, info, val, n = _decode(codes, i, version)
                if o > off and op in (0, 1, 2):
                    unexec += 8 if op == 0 else val
                i += n
            F = regs['rsp'] - unexec
        else:
            F = regs['rsp']
        sp, i = regs['rsp'], 0
        while i < count:
            o, op, info, val, n = _decode(codes, i, version)
            i += n
            if op == 6 or (in_prolog and o > off):
                continue
            if op == 0:
                regs[REGS[info]] = _u64(sp)
                sp += 8
            elif op in (1, 2):
                sp += val
            elif op == 3:
                sp = F
            elif op in (4, 5):
                regs[REGS[info]] = _u64(F + val)
            elif op == 10:
                if info:
                    sp += 8
                rip = _u64(sp)
                sp = _u64(sp + 24)
                machframe = True
        regs['rsp'] = sp
        if not (fl & 4):
            break
        p = u + 4 + 2 * ((count + 1) & ~1)
        rf = struct.unpack('<III', _mem(p, 12))
    if not machframe:
        rip = _u64(regs['rsp'])
        regs['rsp'] += 8
    return regs, rip


def _v(x):
    return gdb.Value(x & 0xffffffffffffffff).cast(gdb.lookup_type('unsigned long'))


class FrameId:
    def __init__(self, sp, pc):
        self.sp = _v(sp)
        self.pc = _v(pc)


class PEUnwinder(Unwinder):
    def __init__(self):
        super().__init__('anywin-pe')

    def __call__(self, pending):
        pc = int(pending.read_register('rip'))
        if module_of(pc) is None and not (pending.level() == 0 and pc < 0x10000):
            return None
        regs = {r: int(pending.read_register(r)) for r in REGS}
        lookup_pc = pc - 1 if pending.level() > 0 else pc
        try:
            r = unwind(regs, pc, lookup_pc)
        except (gdb.MemoryError, ValueError, struct.error):
            return None
        if r is None:
            return None
        caller, rip = r
        ui = pending.create_unwind_info(FrameId(regs['rsp'], pc))
        ui.add_saved_register('rip', _v(rip))
        ui.add_saved_register('rsp', _v(caller['rsp']))
        for name in SAVED:
            ui.add_saved_register(name, _v(caller[name]))
        return ui


def _bt(limit):
    f = gdb.newest_frame()
    n = 0
    while f is not None and n < limit:
        pc = f.pc()
        d = describe(pc)
        if d is None:
            fn = f.name() or '??'
            sal = f.find_sal()
            where = ' %s:%d' % (sal.symtab.filename, sal.line) if sal.symtab else ''
            d = '%s%s' % (fn, where)
        print('#%-3d 0x%016x %s' % (n, pc, d))
        try:
            f = f.older()
        except gdb.error:
            break
        n += 1


class PEBt(gdb.Command):
    """Backtrace with PE frames as module+rva: pe-bt [N]"""

    def __init__(self):
        super().__init__('pe-bt', gdb.COMMAND_STACK)

    def invoke(self, arg, from_tty):
        _bt(int(arg) if arg.strip() else 40)


class PEBtAll(gdb.Command):
    """pe-bt for every thread: pe-bt-all [N]"""

    def __init__(self):
        super().__init__('pe-bt-all', gdb.COMMAND_STACK)

    def invoke(self, arg, from_tty):
        limit = int(arg) if arg.strip() else 25
        sel = gdb.selected_thread()
        for t in sorted(gdb.selected_inferior().threads(), key=lambda t: t.num):
            t.switch()
            print('\n--- thread %d (LWP %d) %s' % (t.num, t.ptid[1], t.name or ''))
            _bt(limit)
        if sel:
            sel.switch()


class PEBtCtx(gdb.Command):
    """Backtrace from a Windows CONTEXT in memory (an exception context): pe-bt-ctx ADDR [N]"""

    def __init__(self):
        super().__init__('pe-bt-ctx', gdb.COMMAND_STACK)

    def invoke(self, arg, from_tty):
        a = gdb.string_to_argv(arg)
        ctx = int(gdb.parse_and_eval(a[0]))
        limit = int(a[1]) if len(a) > 1 else 40
        regs = {r: _u64(ctx + 0x78 + 8 * i) for i, r in enumerate(REGS)}
        pc = _u64(ctx + 0xf8)
        lookup = pc
        for n in range(limit):
            print('#%-3d 0x%016x %s' % (n, pc, describe(pc) or '??'))
            try:
                r = unwind(regs, pc, lookup)
            except (gdb.MemoryError, ValueError, struct.error) as e:
                print('     (unwind stopped: %s)' % e)
                return
            if r is None or not r[1]:
                return
            regs, pc = r
            lookup = pc - 1


class PEAddr(gdb.Command):
    """Module and rva of an address: pe-addr ADDR"""

    def __init__(self):
        super().__init__('pe-addr', gdb.COMMAND_DATA)

    def invoke(self, arg, from_tty):
        pc = int(gdb.parse_and_eval(arg))
        print(describe(pc) or 'not in a PE image')


gdb.unwinder.register_unwinder(None, PEUnwinder(), replace=True)
PEBt()
PEBtAll()
PEAddr()
PEBtCtx()
