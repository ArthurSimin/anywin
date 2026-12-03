/* SEH probe, part 2: the Windows x64 exception paths that crash reporters and large MSVC programs
 * depend on. Built with clang (-fms-extensions, mingw target) like core_seh_try_probe.c.
 *   - RtlVirtualUnwind over chained unwind info (UNW_FLAG_CHAININFO, as MSVC emits for split and
 *     shrink-wrapped functions), version 2 info with EPILOG codes, and PUSH_MACHFRAME. The unwind
 *     data is built by hand in a buffer: the unwinder reads tables, not code.
 *   - vectored exception handlers: called before the frame-based handlers, in list order
 *     (first=1 in front), able to resume; continue handlers run on a resume; removal.
 *   - a call through a NULL function pointer inside __try: the faulting frame (Rip = 0) is walked
 *     as a leaf and __except catches it, with EXCEPTION_EXECUTE_FAULT in the record.
 *   - UnhandledExceptionFilter() called directly runs the top-level filter.
 *   - "fastfail" mode: __fastfail ends the process with STATUS_STACK_BUFFER_OVERRUN, no handler runs.
 * Prints one line per case; exit status is the number of failed cases. */
#include <windows.h>
#include <stdio.h>
#include <string.h>

static int fails;

static void check(const char *name, int ok)
{
    printf("%s %s\n", ok ? "PASS" : "FAIL", name);
    if (!ok)
        fails++;
}

/* ---- RtlVirtualUnwind over hand-built tables ------------------------------------------------- */
static unsigned char img[0x1000] __attribute__((aligned(16)));

static void put16(unsigned off, unsigned v) { memcpy(img + off, &v, 2); }
static void put32(unsigned off, unsigned v) { memcpy(img + off, &v, 4); }
static unsigned code(unsigned prolog_off, unsigned op, unsigned info) { return prolog_off | op << 8 | info << 12; }

static void unwind_tables(void)
{
    DWORD64 base = (DWORD64)img;
    /* primary 0x100-0x200: push rbx; sub rsp, 0x28 (EHANDLER, handler rva 0x1234) */
    img[0x400] = 1 | (UNW_FLAG_EHANDLER << 3);
    img[0x401] = 5; /* prolog size */
    img[0x402] = 2; /* codes */
    img[0x403] = 0;
    put16(0x404, code(5, 2, (0x28 - 8) / 8)); /* ALLOC_SMALL 0x28 */
    put16(0x406, code(1, 0, 3));              /* PUSH_NONVOL rbx */
    put32(0x408, 0x1234);                     /* handler */
    /* fragment 0x300-0x380: saves rsi in the caller's home space, chained to the primary */
    img[0x500] = 1 | (UNW_FLAG_CHAININFO << 3);
    img[0x501] = 0;
    img[0x502] = 2;
    img[0x503] = 0;
    put16(0x504, code(0, 4, 6)); /* SAVE_NONVOL rsi */
    put16(0x506, 0x38 / 8);      /* at F + 0x38 */
    put32(0x508, 0x100);         /* parent RUNTIME_FUNCTION */
    put32(0x50c, 0x200);
    put32(0x510, 0x400);

    RUNTIME_FUNCTION frag = {0x300, 0x380, {0x500}};
    DWORD64 stk[16] = {0};
    stk[5] = 0xb0b0;   /* rbx pushed by the primary */
    stk[6] = 0xcafe;   /* return address */
    stk[7] = 0x5151;   /* rsi saved by the fragment */
    CONTEXT c;
    memset(&c, 0, sizeof c);
    c.Rsp = (DWORD64)stk;
    c.Rip = base + 0x310;
    void *hdata = NULL;
    DWORD64 est = 0;
    PEXCEPTION_ROUTINE h = RtlVirtualUnwind(UNW_FLAG_EHANDLER, base, c.Rip, &frag, &c, &hdata, &est, NULL);
    check("chained unwind info: fragment then parent undone",
          c.Rip == 0xcafe && c.Rsp == (DWORD64)&stk[7] && c.Rbx == 0xb0b0 && c.Rsi == 0x5151);
    check("chained unwind info: frame and handler of the primary entry",
          est == (DWORD64)stk && (DWORD64)h == base + 0x1234 && hdata == img + 0x40c);

    /* version 2: two EPILOG descriptors, then push rbp */
    img[0x600] = 2;
    img[0x601] = 1;
    img[0x602] = 3;
    img[0x603] = 0;
    put16(0x604, code(1, 6, 1)); /* EPILOG: size 1, at the end */
    put16(0x606, code(0, 6, 0));
    put16(0x608, code(1, 0, 5)); /* PUSH_NONVOL rbp */
    RUNTIME_FUNCTION v2 = {0x700, 0x710, {0x600}};
    DWORD64 stk2[4] = {0x7777, 0xbeef, 0, 0};
    memset(&c, 0, sizeof c);
    c.Rsp = (DWORD64)stk2;
    c.Rip = base + 0x705;
    RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, &v2, &c, &hdata, &est, NULL);
    check("version 2 unwind info with EPILOG codes", c.Rip == 0xbeef && c.Rbp == 0x7777 && c.Rsp == (DWORD64)&stk2[2]);

    /* PUSH_MACHFRAME (no error code): RIP, CS, EFLAGS, RSP, SS */
    img[0x800] = 1;
    img[0x801] = 0;
    img[0x802] = 1;
    img[0x803] = 0;
    put16(0x804, code(0, 10, 0));
    RUNTIME_FUNCTION mf = {0x900, 0x910, {0x800}};
    DWORD64 stk3[5] = {0x1111, 0x33, 0x246, 0x2222, 0x2b};
    memset(&c, 0, sizeof c);
    c.Rsp = (DWORD64)stk3;
    c.Rip = base + 0x904;
    RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, &mf, &c, &hdata, &est, NULL);
    check("PUSH_MACHFRAME restores RIP and RSP from the machine frame", c.Rip == 0x1111 && c.Rsp == 0x2222);
}

/* ---- vectored handlers ---------------------------------------------------------------------- */
static char order[32];
static int norder;
static void note(char ch)
{
    if (norder < (int)sizeof order - 1)
        order[norder++] = ch;
}

static LONG WINAPI veh_a(EXCEPTION_POINTERS *ep)
{
    if (ep->ExceptionRecord->ExceptionCode == 0xE0000002)
        note('a');
    return EXCEPTION_CONTINUE_SEARCH;
}

static LONG WINAPI veh_b(EXCEPTION_POINTERS *ep)
{
    DWORD c = ep->ExceptionRecord->ExceptionCode;
    if (c == 0xE0000002) {
        note('b');
        return EXCEPTION_CONTINUE_EXECUTION;
    }
    if (c == 0xE0000003)
        note('v');
    return EXCEPTION_CONTINUE_SEARCH;
}

static LONG WINAPI vch(EXCEPTION_POINTERS *ep)
{
    if (ep->ExceptionRecord->ExceptionCode == 0xE0000002)
        note('c');
    return EXCEPTION_CONTINUE_SEARCH;
}

static int seen_filter(void)
{
    note('f');
    return EXCEPTION_EXECUTE_HANDLER;
}

static void vectored(void)
{
    void *hb = AddVectoredExceptionHandler(0, veh_b);
    void *ha = AddVectoredExceptionHandler(1, veh_a); /* in front of veh_b */
    void *hc = AddVectoredContinueHandler(0, vch);
    norder = 0;
    RaiseException(0xE0000002, 0, 0, NULL); /* veh_b resumes it */
    order[norder] = 0;
    check("vectored handlers in list order, resume, then continue handlers", !strcmp(order, "abc"));

    norder = 0;
    int caught = 0;
    __try {
        RaiseException(0xE0000003, 0, 0, NULL);
    } __except (seen_filter()) {
        caught = 1;
    }
    order[norder] = 0;
    check("vectored handlers run before the frame-based handlers", caught && !strcmp(order, "vf"));

    check("remove returns nonzero for a registered handler",
          RemoveVectoredExceptionHandler(ha) && RemoveVectoredExceptionHandler(hb) && RemoveVectoredContinueHandler(hc));
    check("remove returns zero for an unknown handle", !RemoveVectoredExceptionHandler(ha));
    norder = 0;
    __try {
        RaiseException(0xE0000002, 0, 0, NULL);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    check("removed handlers are not called", norder == 0);
}

/* ---- a call through a NULL function pointer ------------------------------------------------- */
static void (*volatile null_fn)(void);
static ULONG_PTR info0, info1;

static void __attribute__((noinline)) call_null(void)
{
    null_fn();
    __asm__ volatile("" ::: "memory"); /* not a tail call: call_null's own frame is walked too */
}

static int av_filter(EXCEPTION_POINTERS *ep)
{
    if (ep->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION)
        return EXCEPTION_CONTINUE_SEARCH;
    info0 = ep->ExceptionRecord->ExceptionInformation[0];
    info1 = ep->ExceptionRecord->ExceptionInformation[1];
    return EXCEPTION_EXECUTE_HANDLER;
}

static void null_call(void)
{
    int caught = 0;
    __try {
        call_null();
    } __except (av_filter(GetExceptionInformation())) {
        caught = 1;
    }
    check("call through NULL caught by __except (leaf walk from Rip 0)", caught);
    check("call through NULL is an execute fault at address 0", info0 == 8 && info1 == 0);
}

/* ---- UnhandledExceptionFilter called directly ----------------------------------------------- */
static int top_called;
static LONG WINAPI top(EXCEPTION_POINTERS *ep)
{
    top_called = ep->ExceptionRecord->ExceptionCode == 0xE0000004;
    return EXCEPTION_CONTINUE_EXECUTION;
}

static void direct_filter(void)
{
    EXCEPTION_RECORD rec;
    CONTEXT ctx;
    memset(&rec, 0, sizeof rec);
    memset(&ctx, 0, sizeof ctx);
    rec.ExceptionCode = 0xE0000004;
    EXCEPTION_POINTERS ep = {&rec, &ctx};
    SetUnhandledExceptionFilter(top);
    LONG r = UnhandledExceptionFilter(&ep);
    SetUnhandledExceptionFilter(NULL);
    check("UnhandledExceptionFilter runs the top-level filter", top_called && r == EXCEPTION_CONTINUE_EXECUTION);
    check("UnhandledExceptionFilter without a filter: terminate", UnhandledExceptionFilter(&ep) == EXCEPTION_EXECUTE_HANDLER);
}

/* ---- __fastfail ------------------------------------------------------------------------------- */
static LONG WINAPI ff_veh(EXCEPTION_POINTERS *ep)
{
    (void)ep;
    printf("handler ran\n");
    fflush(stdout);
    return EXCEPTION_CONTINUE_SEARCH;
}

static int fastfail(void)
{
    AddVectoredExceptionHandler(1, ff_veh);
    SetUnhandledExceptionFilter(ff_veh);
    printf("before\n");
    fflush(stdout);
    __try {
        __asm__ volatile("int $0x29" ::"c"(7)); /* __fastfail(7) */
    } __except (ff_veh(GetExceptionInformation()), EXCEPTION_EXECUTE_HANDLER) {
    }
    printf("after\n");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc > 1 && !strcmp(argv[1], "fastfail"))
        return fastfail();
    unwind_tables();
    vectored();
    null_call();
    direct_filter();
    printf("done failures=%d\n", fails);
    return fails;
}
