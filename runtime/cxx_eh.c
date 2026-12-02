/* anywin runtime - MSVC C++ exception support (vcruntime140).
 *
 * _CxxThrowException raises the C++ exception code 0xE06D7363 through the runtime's Windows x64
 * SEH dispatcher (seh.c) with the MSVC parameters (magic, object, ThrowInfo, image base).
 * __CxxFrameHandler3/4 are the language handlers of MSVC-compiled C++ frames. They do not
 * implement catch blocks or destructor unwinding yet: they let the exception pass (continue
 * search), so a C++ exception thrown by MSVC code ends as an unhandled exception that is
 * reported, instead of being silently mishandled. Frames compiled by MinGW (libgcc's SEH
 * personality) are unaffected.
 *
 * __current_exception / __current_exception_context are per-thread slots that vcruntime's
 * startup code and the unhandled-exception filter read. */
#include "aw.h"
#include "modules.h"

#define CXX_EXCEPTION 0xE06D7363u
#define CXX_MAGIC 0x19930520u
#define EXCEPTION_NONCONTINUABLE 1

extern void WINAPI __aw_kernel32_RaiseException(DWORD code, DWORD flags, DWORD nargs, const ULONG_PTR *args);

static __thread void *cur_exception;
static __thread void *cur_context;

API(msvcrt, void **, __current_exception, (void)) { return &cur_exception; }
API(msvcrt, void **, __current_exception_context, (void)) { return &cur_context; }

API(msvcrt, void, _CxxThrowException, (void *obj, void *throw_info))
{
    ULONG_PTR args[4];
    int mi = aw_mod_find_addr((uint64_t)(uintptr_t)throw_info);
    const aw_module *m = mi >= 0 ? aw_mod_get(mi) : NULL;
    args[0] = CXX_MAGIC;
    args[1] = (ULONG_PTR)obj;
    args[2] = (ULONG_PTR)throw_info;
    args[3] = m ? (ULONG_PTR)m->base : 0;
    TRACE("_CxxThrowException(obj=%p, throwinfo=%p)", obj, throw_info);
    __aw_kernel32_RaiseException(CXX_EXCEPTION, EXCEPTION_NONCONTINUABLE, 4, args);
}

/* language handlers: ExceptionContinueSearch (1) for dispatch and unwind alike */
static int warned;
static int cxx_handler(void *rec)
{
    if (rec && *(DWORD *)rec == CXX_EXCEPTION && !__atomic_exchange_n(&warned, 1, __ATOMIC_RELAXED))
        aw_log("C++ exception passes through an MSVC C++ frame: catch blocks of MSVC-compiled code are not "
               "supported");
    return 1;
}
API(msvcrt, int, __CxxFrameHandler4, (void *rec, uint64_t frame, void *ctx, void *dc))
{
    (void)frame, (void)ctx, (void)dc;
    return cxx_handler(rec);
}
API(msvcrt, int, __CxxFrameHandler3, (void *rec, uint64_t frame, void *ctx, void *dc))
{
    (void)frame, (void)ctx, (void)dc;
    return cxx_handler(rec);
}

/* msvcrt.dll's name for the same x64 language handler */
ALIAS(msvcrt, __CxxFrameHandler, __aw_msvcrt___CxxFrameHandler3);

/* std::exception's message storage (vcruntime's __std_exception_data) */
typedef struct {
    const char *what;
    BYTE do_free;
} std_exception_data;

API(msvcrt, void, __std_exception_copy, (const std_exception_data *from, std_exception_data *to))
{
    if (from->do_free && from->what) {
        char *s = strdup(from->what);
        to->what = s;
        to->do_free = s != NULL;
    } else {
        to->what = from->what;
        to->do_free = 0;
    }
}

API(msvcrt, void, __std_exception_destroy, (std_exception_data *d))
{
    if (d->do_free)
        free((void *)d->what);
    d->what = NULL;
    d->do_free = 0;
}

/* pointer-to-member displacement of a base class: this + mdisp, through the vbtable when pdisp >= 0 */
typedef struct {
    int mdisp, pdisp, vdisp;
} PMD;

API(msvcrt, void *, __AdjustPointer, (void *p, const PMD *pmd))
{
    char *r = (char *)p + pmd->mdisp;
    if (pmd->pdisp >= 0) {
        const char *vbt = *(const char **)((char *)p + pmd->pdisp);
        r += *(const int *)(vbt + pmd->vdisp) + pmd->pdisp;
    }
    return r;
}
