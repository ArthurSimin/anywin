/* anywin runtime - msvcp140 (MSVC C++ standard library, x64) internal header.
 *
 * Object layouts follow the MSVC STL of Visual Studio 2015-2022 on x64 (github.com/microsoft/STL,
 * stl/inc/xiosbase, ios, streambuf, istream, ostream), because the program's inlined header code
 * touches the fields directly. Only char-based (narrow) streams are provided.
 *
 *   ios_base      72 bytes: vptr, _Stdstr, _Mystate, _Except, _Fmtfl, _Prec, _Wide, _Arr, _Calls, _Ploc
 *   basic_ios     96 bytes: ios_base, _Mystrbuf, _Tiestr, _Fillch
 *   streambuf    104 bytes: vptr, six buffer pointers reached through indirection pointers, _Plocale
 *   istream      vbptr, _Chcount, [virtual basic_ios]
 *   ostream      vbptr, [virtual basic_ios]
 *   iostream     istream part (vbptr, _Chcount), ostream part (vbptr), [virtual basic_ios]
 */
#ifndef AW_MSVCP_H
#define AW_MSVCP_H
#include "aw.h"

/* ---- stream state / format flags ------------------------------------------------------------- */
enum { IOS_GOOD = 0, IOS_EOF = 1, IOS_FAIL = 2, IOS_BAD = 4, IOS_STATMASK = 0x17 };
enum {
    FMT_SKIPWS = 0x1, FMT_UNITBUF = 0x2, FMT_UPPERCASE = 0x4, FMT_SHOWBASE = 0x8, FMT_SHOWPOINT = 0x10,
    FMT_SHOWPOS = 0x20, FMT_LEFT = 0x40, FMT_RIGHT = 0x80, FMT_INTERNAL = 0x100, FMT_DEC = 0x200,
    FMT_OCT = 0x400, FMT_HEX = 0x800, FMT_SCIENTIFIC = 0x1000, FMT_FIXED = 0x2000, FMT_BOOLALPHA = 0x4000,
    FMT_ADJUSTFIELD = 0x1c0, FMT_BASEFIELD = 0xe00, FMT_FLOATFIELD = 0x3000
};

typedef struct msvcp_streambuf msvcp_streambuf;

typedef struct {
    void **vptr;
    uint64_t stdstr;
    int mystate, except, fmtfl;
    int64_t prec, wide;
    void *arr, *calls, *ploc;
} msvcp_ios_base; /* 72 */

typedef struct {
    msvcp_ios_base base;
    msvcp_streambuf *strbuf;
    void *tie; /* basic_ostream* (the ostream subobject) */
    char fillch;
} msvcp_basic_ios; /* 96 */

struct msvcp_streambuf {
    void **vptr;
    char *gfirst, *pfirst, **igfirst, **ipfirst;
    char *gnext, *pnext, **ignext, **ipnext;
    int gcount, pcount;
    int *igcount, *ipcount;
    void *plocale;
}; /* 104 */

_Static_assert(sizeof(msvcp_ios_base) == 72, "ios_base layout");
_Static_assert(sizeof(msvcp_basic_ios) == 96, "basic_ios layout");
_Static_assert(sizeof(msvcp_streambuf) == 104, "basic_streambuf layout");
_Static_assert(offsetof(msvcp_basic_ios, strbuf) == 72, "basic_ios::_Mystrbuf");
_Static_assert(offsetof(msvcp_streambuf, plocale) == 96, "basic_streambuf::_Plocale");

/* virtual slots of basic_streambuf */
enum {
    SB_DTOR, SB_LOCK, SB_UNLOCK, SB_OVERFLOW, SB_PBACKFAIL, SB_SHOWMANYC, SB_UNDERFLOW, SB_UFLOW, SB_XSGETN,
    SB_XSPUTN, SB_SEEKOFF, SB_SEEKPOS, SB_SETBUF, SB_SYNC, SB_IMBUE, SB_NSLOTS
};

/* ---- C++ exceptions (msvcp_exc.c) -------------------------------------------------------------- */
enum {
    MX_EXCEPTION, MX_BAD_ALLOC, MX_LOGIC_ERROR, MX_LENGTH_ERROR, MX_OUT_OF_RANGE, MX_BAD_FUNCTION_CALL,
    MX_RUNTIME_ERROR, MX_SYSTEM_ERROR, MX_IOS_FAILURE, MX_INVALID_ARGUMENT, MX_BAD_CAST, MX_BAD_TYPEID,
    MX_COUNT
};

/* Queues a C++ exception of class `cls` (message `msg`, error value `code` for system_error) on this
 * thread. It is raised when the exported entry point that is running returns to its stub (see
 * MSVCP_THROWING): the SEH walk of the runtime does not cross C frames of the runtime, so the
 * exception is raised from a stub that has the caller's frame as its own. The first queued exception
 * of a call wins. */
#define MX_RETHROW (-1) /* msvcp_throw_later(MX_RETHROW, ...) is `throw;` */
void msvcp_throw_later(int cls, const char *msg, int code);
const char *msvcp_syserror_msg(int errc_value);
void *WINAPI msvcp_pending_take(void);
/* Set while an exception is queued on this thread; read directly by the MSVCP_THROWING stubs. */
extern __thread int msvcp_pend_flag;
/* Saves and clears / restores the queued exception around a call into program code, which may run
 * throwing entry points of its own that would otherwise take (and raise) ours. */
typedef struct {
    int flag;
    uint64_t args[4];
} msvcp_pend_save_t;
void msvcp_pend_save(msvcp_pend_save_t *s);
void msvcp_pend_restore(const msvcp_pend_save_t *s);
BYTE WINAPI msvcp_uncaught_exception(void);

/* An exported entry point that may throw: `impl` is a C function with the same signature, called by
 * a small stub that raises the queued exception, if any, as if the stub's caller had called
 * RaiseException. `fn` is the exported symbol (declared `ret WINAPI fn args;` before). The stub
 * returns what impl returned (rax) otherwise, after one thread-local flag test (initial-exec TLS
 * access, valid in both the static and the dynamic -no-pie link); entry points that return floating point or structs in
 * xmm registers must not use it. */
#define MSVCP_THROWING(fn, impl)                                                                          \
    __asm__(".text\n\t.p2align 4\n\t.globl " #fn "\n" #fn ":\n"                                            \
            "\tsub $40, %rsp\n"                                                                           \
            "\tcall " #impl "\n"                                                                          \
            "\tmov msvcp_pend_flag@gottpoff(%rip), %rcx\n"                                                \
            "\tcmpl $0, %fs:(%rcx)\n"                                                                     \
            "\tjne 1f\n"                                                                                  \
            "\tadd $40, %rsp\n"                                                                           \
            "\tret\n"                                                                                     \
            "1:\tcall msvcp_pending_take\n"                                                               \
            "\tadd $40, %rsp\n"                                                                           \
            "\tmov %rax, %r9\n"                                                                           \
            "\tmov $0xE06D7363, %ecx\n"                                                                   \
            "\tmov $1, %edx\n"                                                                            \
            "\tmov $4, %r8d\n"                                                                            \
            "\tjmp __aw_kernel32_RaiseException\n")

/* Defines an exported, possibly throwing function of module `mod`:
 * AW_EXPORT_THROWING(msvcrt, "?f@@YAXXZ", void, name, (args)) { body } */
#define AW_EXPORT_THROWING(mod, expname, ret, cname, args)                                                \
    ret WINAPI cname args;                                                                                \
    __attribute__((used)) ret WINAPI cname##_impl args;                                                   \
    MSVCP_THROWING(cname, cname##_impl);                                                                  \
    AW_EXPORT_ASM(mod, expname, cname);                                                                   \
    __attribute__((used)) ret WINAPI cname##_impl args
#define MSVCP_EXPORT_THROWING(expname, ret, cname, args) AW_EXPORT_THROWING(msvcp140, expname, ret, cname, args)

/* ---- shared stream helpers (msvcp_ios.c) ------------------------------------------------------- */
void msvcp_ios_setstate(msvcp_basic_ios *ios, int state);
#endif
