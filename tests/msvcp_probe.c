/* Probe for the msvcp140 namespace (MSVC C++ standard library, x64): the C threading layer, narrow
 * iostreams driven by hand-built objects with the MSVC STL layouts, and the C++ exceptions the
 * library throws, caught through SEH with their ThrowInfo/RTTI tables checked.
 *
 * Built with clang for the mingw target (it has __try and accepts decorated names as asm labels);
 * tests/msvcp_basic.sh makes the import library from the IMPF/IMPD declarations below and links
 * with mingw gcc. No CRT (-nostdlib -e entry). Prints "name=ok|FAIL" per check, then failures=N. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

void *memset(void *d, int c, size_t n) { unsigned char *p = d; while (n--) *p++ = (unsigned char)c; return d; }
void *memcpy(void *d, const void *s, size_t n) { unsigned char *p = d; const unsigned char *q = s; while (n--) *p++ = *q++; return d; }

#define IMPF(ret, name, args, mangled) __declspec(dllimport) ret name args __asm__(mangled)
#define IMPD(type, name, mangled) __declspec(dllimport) extern type name __asm__(mangled)
#define CT "DU?$char_traits@D@std@@"
#define SB "?$basic_streambuf@" CT "@std@@"
#define OS "?$basic_ostream@" CT "@std@@"
#define IS "?$basic_istream@" CT "@std@@"
#define IOS "?$basic_ios@" CT "@std@@"
#define IOSTR "?$basic_iostream@" CT "@std@@"
#define SBP "PEAV?$basic_streambuf@" CT "@1@"

/* ---- imports --------------------------------------------------------------------------------------- */
IMPF(void *, sb_ctor, (void *), "??0" SB "IEAA@XZ");
IMPF(void, sb_dtor, (void *), "??1" SB "UEAA@XZ");
IMPF(int, sb_sputc, (void *, char), "?sputc@" SB "QEAAHD@Z");
IMPF(long long, sb_sputn, (void *, const char *, long long), "?sputn@" SB "QEAA_JPEBD_J@Z");
IMPF(char *, sb_gptr, (void *), "?gptr@" SB "IEBAPEADXZ");
IMPF(char *, sb_pptr, (void *), "?pptr@" SB "IEBAPEADXZ");
IMPF(void, sb_gbump, (void *, int), "?gbump@" SB "IEAAXH@Z");
IMPF(void, sb_Lock, (void *), "?_Lock@" SB "UEAAXXZ");
IMPF(void, sb_Unlock, (void *), "?_Unlock@" SB "UEAAXXZ");
IMPF(int, sb_overflow, (void *, int), "?overflow@" SB "MEAAHH@Z");
IMPF(int, sb_pbackfail, (void *, int), "?pbackfail@" SB "MEAAHH@Z");
IMPF(long long, sb_showmanyc, (void *), "?showmanyc@" SB "MEAA_JXZ");
IMPF(int, sb_underflow, (void *), "?underflow@" SB "MEAAHXZ");
IMPF(int, sb_uflow, (void *), "?uflow@" SB "MEAAHXZ");
IMPF(long long, sb_xsgetn, (void *, char *, long long), "?xsgetn@" SB "MEAA_JPEAD_J@Z");
IMPF(long long, sb_xsputn, (void *, const char *, long long), "?xsputn@" SB "MEAA_JPEBD_J@Z");
IMPF(void *, sb_seekoff, (void *, void *, long long, int, int), "?seekoff@" SB "MEAA?AV?$fpos@U_Mbstatet@@@2@_JHH@Z");
IMPF(void *, sb_seekpos, (void *, void *, void *, int), "?seekpos@" SB "MEAA?AV?$fpos@U_Mbstatet@@@2@V32@H@Z");
IMPF(void *, sb_setbuf, (void *, char *, long long), "?setbuf@" SB "MEAAPEAV12@PEAD_J@Z");
IMPF(int, sb_sync, (void *), "?sync@" SB "MEAAHXZ");
IMPF(void, sb_imbue, (void *, const void *), "?imbue@" SB "MEAAXAEBVlocale@2@@Z");
IMPD(const long long, BADOFF, "?_BADOFF@std@@3_JB");

IMPF(void *, ios_ctor, (void *), "??0" IOS "IEAA@XZ");
IMPF(void, ios_dtor, (void *), "??1" IOS "UEAA@XZ");
IMPF(void, ios_setstate, (void *, int, unsigned char), "?setstate@" IOS "QEAAXH_N@Z");
IMPF(int, ios_flags, (const void *), "?flags@ios_base@std@@QEBAHXZ");
IMPF(unsigned char, ios_good, (const void *), "?good@ios_base@std@@QEBA_NXZ");
IMPF(long long, ios_width_get, (const void *), "?width@ios_base@std@@QEBA_JXZ");
IMPF(long long, ios_width_set, (void *, long long), "?width@ios_base@std@@QEAA_J_J@Z");
IMPF(void, Ios_base_dtor, (void *), "?_Ios_base_dtor@ios_base@std@@CAXPEAV12@@Z");
IMPD(void *, vt_ios_base, "??_7ios_base@std@@6B@");
IMPD(void *, vt_basic_ios, "??_7" IOS "6B@");

IMPF(void *, os_ctor, (void *, void *, unsigned char, unsigned char), "??0" OS "QEAA@" SBP "_N@Z");
IMPF(void *, os_flush, (void *), "?flush@" OS "QEAAAEAV12@XZ");
IMPF(void, os_Osfx, (void *), "?_Osfx@" OS "QEAAXXZ");
IMPF(void *, os_ushort, (void *, unsigned short), "??6" OS "QEAAAEAV01@G@Z");
IMPF(void *, os_int, (void *, int), "??6" OS "QEAAAEAV01@H@Z");
IMPF(void *, os_uint, (void *, unsigned), "??6" OS "QEAAAEAV01@I@Z");
IMPF(void *, os_ulong, (void *, unsigned long), "??6" OS "QEAAAEAV01@K@Z");
IMPF(void *, os_ullong, (void *, unsigned long long), "??6" OS "QEAAAEAV01@_K@Z");
IMPF(void *, os_double, (void *, double), "??6" OS "QEAAAEAV01@N@Z");
IMPF(void *, os_manip, (void *, void *(*)(void *)), "??6" OS "QEAAAEAV01@P6AAEAVios_base@1@AEAV21@@Z@Z");
IMPF(void *, os_put, (void *, char), "?put@" OS "QEAAAEAV12@D@Z");

IMPF(int, is_peek, (void *), "?peek@" IS "QEAAHXZ");
IMPF(int, is_get, (void *), "?get@" IS "QEAAHXZ");
IMPF(void *, is_get_str, (void *, char *, long long), "?get@" IS "QEAAAEAV12@PEAD_J@Z");
IMPF(void *, is_double, (void *, double *), "??5" IS "QEAAAEAV01@AEAN@Z");
IMPF(void *, is_int, (void *, int *), "??5" IS "QEAAAEAV01@AEAH@Z");
IMPF(void *, is_float, (void *, float *), "??5" IS "QEAAAEAV01@AEAM@Z");
IMPF(void *, is_uint, (void *, unsigned *), "??5" IS "QEAAAEAV01@AEAI@Z");
IMPF(void *, is_ushort, (void *, unsigned short *), "??5" IS "QEAAAEAV01@AEAG@Z");
IMPF(void *, is_ullong, (void *, unsigned long long *), "??5" IS "QEAAAEAV01@AEA_K@Z");
IMPF(void *, is_manip, (void *, void *(*)(void *)), "??5" IS "QEAAAEAV01@P6AAEAV01@AEAV01@@Z@Z");
IMPF(void *, is_ignore, (void *, long long, int), "?ignore@" IS "QEAAAEAV12@_JH@Z");
IMPF(void, is_dtor, (void *), "??1" IS "UEAA@XZ");
IMPF(void, os_dtor, (void *), "??1" OS "UEAA@XZ");
IMPF(char *, sb_Pninc, (void *), "?_Pninc@" SB "IEAAPEADXZ");
IMPF(void, ios_exc_set, (void *, int), "?exceptions@ios_base@std@@QEAAXH@Z");
IMPF(void *, iostr_ctor, (void *, void *, unsigned char), "??0" IOSTR "QEAA@" SBP "@Z");
IMPF(void, iostr_dtor, (void *), "??1" IOSTR "UEAA@XZ");

IMPF(void, Xlength_error, (const char *), "?_Xlength_error@std@@YAXPEBD@Z");
IMPF(void, Xinvalid_argument, (const char *), "?_Xinvalid_argument@std@@YAXPEBD@Z");
IMPF(void, Xout_of_range, (const char *), "?_Xout_of_range@std@@YAXPEBD@Z");
IMPF(void, Xbad_alloc, (void), "?_Xbad_alloc@std@@YAXXZ");
IMPF(void, Xbad_function_call, (void), "?_Xbad_function_call@std@@YAXXZ");
IMPF(void, Throw_C_error, (int), "?_Throw_C_error@std@@YAXH@Z");
IMPF(void, Throw_Cpp_error, (int), "?_Throw_Cpp_error@std@@YAXH@Z");
IMPF(const char *, Syserror_map, (int), "?_Syserror_map@std@@YAPEBDH@Z");
typedef void (*nh_t)(void);
IMPF(nh_t, set_new_handler, (nh_t), "?set_new_handler@std@@YAP6AXXZP6AXXZ@Z");
IMPF(unsigned char, uncaught_exception, (void), "?uncaught_exception@std@@YA_NXZ");

IMPF(void, Mtx_init_in_situ, (void *, int), "_Mtx_init_in_situ");
IMPF(void, Mtx_destroy_in_situ, (void *), "_Mtx_destroy_in_situ");
IMPF(int, Mtx_init, (void **, int), "_Mtx_init");
IMPF(void, Mtx_destroy, (void *), "_Mtx_destroy");
IMPF(int, Mtx_lock, (void *), "_Mtx_lock");
IMPF(int, Mtx_trylock, (void *), "_Mtx_trylock");
IMPF(int, Mtx_unlock, (void *), "_Mtx_unlock");
IMPF(void, Cnd_init_in_situ, (void *), "_Cnd_init_in_situ");
IMPF(void, Cnd_destroy_in_situ, (void *), "_Cnd_destroy_in_situ");
IMPF(int, Cnd_init, (void **), "_Cnd_init");
IMPF(void, Cnd_destroy, (void *), "_Cnd_destroy");
IMPF(int, Cnd_wait, (void *, void *), "_Cnd_wait");
IMPF(int, Cnd_timedwait_for, (void *, void *, unsigned), "_Cnd_timedwait_for_unchecked");
IMPF(int, Cnd_signal, (void *), "_Cnd_signal");
IMPF(int, Cnd_broadcast, (void *), "_Cnd_broadcast");
IMPF(void, Cnd_register_at_thread_exit, (void *, void *, int *), "_Cnd_register_at_thread_exit");
IMPF(void, Cnd_do_broadcast_at_thread_exit, (void), "_Cnd_do_broadcast_at_thread_exit");

typedef struct {
    void *hnd;
    unsigned id;
} thrd_t_;
IMPF(int, Thrd_start, (thrd_t_ *, DWORD(WINAPI *)(void *), void *), "_Thrd_start");
IMPF(int, Thrd_join, (thrd_t_, int *), "_Thrd_join");
IMPF(unsigned, Thrd_id, (void), "_Thrd_id");

/* ---- reporting ------------------------------------------------------------------------------------- */
static HANDLE out;
static int fails;

static DWORD slen(const char *s) { DWORD n = 0; while (s[n]) n++; return n; }
static void put(const char *s) { DWORD w; WriteFile(out, s, slen(s), &w, NULL); }
static void putu(unsigned long long v)
{
    char b[24]; int i = 23; b[i] = 0;
    do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v);
    put(b + i);
}
static void check(const char *what, int ok)
{
    put(what);
    if (ok) put("=ok\n");
    else { put("=FAIL\n"); fails++; }
}
static int seq(const char *a, const char *b) { while (*a && *a == *b) a++, b++; return *a == *b; }
static int seqn(const char *a, const char *b, int n) { for (; n; n--, a++, b++) if (*a != *b) return 0; return 1; }
static void show(const char *what, const char *got)
{
    put("  "); put(what); put(" got '"); put(got); put("'\n");
}

/* ---- threads ----------------------------------------------------------------------------------------- */
static char mtx_buf[80] __attribute__((aligned(16)));
static char rmtx_buf[80] __attribute__((aligned(16)));
static char zmtx_buf[80] __attribute__((aligned(16))); /* never initialised: all-zero storage */
static char cnd_buf[72] __attribute__((aligned(16)));
static volatile long counter;
static volatile int flag, ready, woke;

static DWORD WINAPI count_thread(void *arg)
{
    for (int i = 0; i < 2000; i++) {
        Mtx_lock(mtx_buf);
        counter = counter + 1;
        Mtx_unlock(mtx_buf);
    }
    return (DWORD)(ULONG_PTR)arg;
}

static volatile int try_result = -1;
static DWORD WINAPI try_thread(void *arg)
{
    try_result = Mtx_trylock(rmtx_buf);
    if (try_result == 0) Mtx_unlock(rmtx_buf);
    return 0;
}

static DWORD WINAPI wait_thread(void *arg)
{
    Mtx_lock(mtx_buf);
    __atomic_add_fetch(&ready, 1, __ATOMIC_SEQ_CST);
    while (!flag) Cnd_wait(cnd_buf, mtx_buf);
    __atomic_add_fetch(&woke, 1, __ATOMIC_SEQ_CST);
    Mtx_unlock(mtx_buf);
    return 0;
}

static volatile int exit_flag, exit_registered;
static DWORD WINAPI exit_note_thread(void *arg)
{
    Mtx_lock(mtx_buf);
    Cnd_register_at_thread_exit(cnd_buf, mtx_buf, (int *)&exit_flag);
    exit_registered = 1;
    Sleep(30);
    Cnd_do_broadcast_at_thread_exit(); /* what a thread's trampoline does when it ends */
    return 0;
}

static void test_threads(void)
{
    Mtx_init_in_situ(mtx_buf, 1);
    thrd_t_ t1, t2;
    check("thrd_start1", Thrd_start(&t1, count_thread, (void *)7) == 0 && t1.hnd);
    check("thrd_start2", Thrd_start(&t2, count_thread, (void *)9) == 0);
    int c1 = -1, c2 = -1;
    check("thrd_join1", Thrd_join(t1, &c1) == 0 && c1 == 7);
    check("thrd_join2", Thrd_join(t2, &c2) == 0 && c2 == 9);
    check("mutex_counter", counter == 4000);
    check("thrd_id", Thrd_id() == GetCurrentThreadId());
    check("thrd_id_thread_differs", t1.id != Thrd_id() && t1.id != t2.id);

    /* all-zero storage is an unlocked plain mutex (the constexpr constructor of newer headers) */
    check("zero_mutex_lock", Mtx_lock(zmtx_buf) == 0 && Mtx_unlock(zmtx_buf) == 0 && Mtx_lock(zmtx_buf) == 0);
    Mtx_unlock(zmtx_buf);

    /* recursive + try */
    Mtx_init_in_situ(rmtx_buf, 0x100 | 2);
    check("rec_lock1", Mtx_lock(rmtx_buf) == 0);
    check("rec_lock2", Mtx_lock(rmtx_buf) == 0);
    check("rec_trylock_owner", Mtx_trylock(rmtx_buf) == 0);
    thrd_t_ t3;
    try_result = -1;
    Thrd_start(&t3, try_thread, NULL);
    Thrd_join(t3, NULL);
    check("rec_trylock_other_busy", try_result == 3);
    Mtx_unlock(rmtx_buf); Mtx_unlock(rmtx_buf); Mtx_unlock(rmtx_buf);
    try_result = -1;
    Thrd_start(&t3, try_thread, NULL);
    Thrd_join(t3, NULL);
    check("rec_released", try_result == 0);
    Mtx_destroy_in_situ(rmtx_buf);

    /* heap mutex and condition variable */
    void *hm = NULL, *hc = NULL;
    check("mtx_init_alloc", Mtx_init(&hm, 1) == 0 && hm);
    check("cnd_init_alloc", Cnd_init(&hc) == 0 && hc);
    check("heap_lock", Mtx_lock(hm) == 0);
    check("cnd_timedwait", Cnd_timedwait_for(hc, hm, 30) == 2); /* _Thrd_timedout, mutex re-acquired */
    check("heap_unlock", Mtx_unlock(hm) == 0);
    Mtx_destroy(hm);
    Cnd_destroy(hc);

    /* condition variable: three waiters released by one broadcast */
    Cnd_init_in_situ(cnd_buf);
    thrd_t_ w[3];
    for (int i = 0; i < 3; i++) Thrd_start(&w[i], wait_thread, NULL);
    for (int i = 0; i < 1000 && ready < 3; i++) Sleep(5);
    Sleep(20);
    check("cnd_waiters_blocked", ready == 3 && woke == 0);
    Mtx_lock(mtx_buf);
    flag = 1;
    Mtx_unlock(mtx_buf);
    Cnd_broadcast(cnd_buf);
    for (int i = 0; i < 3; i++) Thrd_join(w[i], NULL);
    check("cnd_broadcast_all", woke == 3);

    /* signal wakes one */
    flag = 0; ready = 0; woke = 0;
    thrd_t_ s[2];
    for (int i = 0; i < 2; i++) Thrd_start(&s[i], wait_thread, NULL);
    for (int i = 0; i < 1000 && ready < 2; i++) Sleep(5);
    Sleep(20);
    Mtx_lock(mtx_buf); flag = 1; Mtx_unlock(mtx_buf);
    Cnd_signal(cnd_buf);
    for (int i = 0; i < 400 && woke < 1; i++) Sleep(5);
    check("cnd_signal_one", woke == 1);
    Cnd_broadcast(cnd_buf);
    Thrd_join(s[0], NULL); Thrd_join(s[1], NULL);
    check("cnd_signal_rest", woke == 2);

    /* notify at thread exit: the exiting thread unlocks the mutex it held and broadcasts */
    thrd_t_ e;
    Thrd_start(&e, exit_note_thread, NULL);
    for (int i = 0; i < 1000 && !exit_registered; i++) Sleep(2);
    Mtx_lock(mtx_buf); /* blocks until the thread has released it at its exit */
    check("exit_note_flag", exit_flag == 1);
    Mtx_unlock(mtx_buf);
    Thrd_join(e, NULL);
    check("msvcp_case_getproc", GetProcAddress(LoadLibraryA("MSVCP140.dll"), "_Mtx_lock") != NULL);
}

/* ---- C++ exceptions ------------------------------------------------------------------------------------ */
typedef struct {
    DWORD code, nparams;
    ULONG_PTR info[4];
    char names[320];
    char what[160], copywhat[160];
    int nnames, copy_ok, unwind_ok, col_ok;
    int val;
    const char *catname, *catmsg;
} caught_t;
static caught_t C;

static void append(char *dst, int cap, const char *s)
{
    int n = (int)slen(dst);
    while (*s && n < cap - 1) dst[n++] = *s++;
    dst[n] = 0;
}

static int filt(EXCEPTION_POINTERS *ep)
{
    EXCEPTION_RECORD *r = ep->ExceptionRecord;
    memset(&C, 0, sizeof C);
    C.code = r->ExceptionCode;
    C.nparams = r->NumberParameters;
    if (r->ExceptionCode != 0xE06D7363 || r->NumberParameters < 4)
        return EXCEPTION_EXECUTE_HANDLER;
    for (int i = 0; i < 4; i++) C.info[i] = r->ExceptionInformation[i];
    char *base = (char *)C.info[3];
    unsigned *ti = (unsigned *)C.info[2];
    unsigned *cta = (unsigned *)(base + ti[3]);
    C.nnames = (int)cta[0];
    for (int i = 0; i < C.nnames; i++) {
        unsigned *ct = (unsigned *)(base + cta[1 + i]);
        append(C.names, sizeof C.names, base + ct[1] + 16);
        append(C.names, sizeof C.names, "|");
    }
    char *obj = (char *)C.info[1];
    void **vt = *(void ***)obj;
    const char *(*what)(void *) = (const char *(*)(void *))vt[1];
    append(C.what, sizeof C.what, what(obj));
    /* the first catchable type: copy constructor of the type, then the unwind destructor */
    unsigned *ct0 = (unsigned *)(base + cta[1]);
    int size = (int)ct0[5];
    static char tmp[64];
    memset(tmp, 0xcc, sizeof tmp);
    void (*copy)(void *, void *) = (void (*)(void *, void *))(base + ct0[6]);
    copy(tmp, obj);
    void **cvt = *(void ***)tmp;
    append(C.copywhat, sizeof C.copywhat, ((const char *(*)(void *))cvt[1])(tmp));
    C.copy_ok = seq(C.what, C.copywhat) && size >= 24 && (unsigned char)tmp[size] == 0xcc;
    void (*unwind)(void *) = (void (*)(void *))(base + ti[1]);
    unwind(tmp);
    C.unwind_ok = ((const char **)tmp)[1] == NULL;
    /* the complete object locator in front of the vftable: signature 1, self RVA gives the base */
    unsigned *col = (unsigned *)vt[-1];
    C.col_ok = col && col[0] == 1 && (char *)col - col[5] == base && seq(base + col[3] + 16, C.names);
    if (!C.col_ok && col && col[0] == 1 && (char *)col - col[5] == base) {
        /* the type descriptor of the locator is the first catchable type */
        const char *a = base + col[3] + 16, *b = base + ct0[1] + 16;
        C.col_ok = seq(a, b);
    }
    if (C.nnames > 0 && size == 40) {
        C.val = *(int *)(obj + 24);
        const void *cat = *(void **)(obj + 32);
        void **cv = *(void ***)cat;
        C.catname = ((const char *(*)(const void *))cv[1])(cat);
        static char str[40];
        memset(str, 0, sizeof str);
        ((void *(*)(const void *, void *, int))cv[2])(cat, str, C.val);
        C.catmsg = (const char *)(*(unsigned long long *)(str + 24) < 16 ? str : *(char **)str);
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

static int try_call(void (*fn)(void *), void *a)
{
    __try {
        fn(a);
    } __except (filt(GetExceptionInformation())) {
        return 1;
    }
    return 0;
}

static void t_xlen(void *a) { Xlength_error((const char *)a); }
static void t_xinvalid(void *a) { Xinvalid_argument((const char *)a); }
static void t_xrange(void *a) { Xout_of_range((const char *)a); }
static void t_xalloc(void *a) { Xbad_alloc(); }
static void t_xfcall(void *a) { Xbad_function_call(); }
static void t_cerr(void *a) { Throw_C_error((int)(ULONG_PTR)a); }
static void t_cpperr(void *a) { Throw_Cpp_error((int)(ULONG_PTR)a); }
static void t_nothing(void *a) { (void)a; Mtx_lock(zmtx_buf); Mtx_unlock(zmtx_buf); }

static void h1(void) {}

static void test_exceptions(void)
{
    check("xlength_raises", try_call(t_xlen, "vector too long") == 1);
    check("xlength_code", C.code == 0xE06D7363 && C.nparams == 4 && C.info[0] == 0x19930520);
    check("xlength_types", seq(C.names, ".?AVlength_error@std@@|.?AVlogic_error@std@@|.?AVexception@std@@|"));
    check("xlength_what", seq(C.what, "vector too long"));
    check("xlength_copy_unwind", C.copy_ok && C.unwind_ok);
    check("xlength_locator", C.col_ok);
    if (!seq(C.what, "vector too long")) show("what", C.what);
    if (!C.col_ok) show("names", C.names);

    check("xrange", try_call(t_xrange, "invalid string position") == 1 &&
                        seq(C.names, ".?AVout_of_range@std@@|.?AVlogic_error@std@@|.?AVexception@std@@|") &&
                        seq(C.what, "invalid string position") && C.copy_ok && C.unwind_ok);
    check("xinvalid_argument", try_call(t_xinvalid, "bad arg") == 1 &&
                                   seq(C.names, ".?AVinvalid_argument@std@@|.?AVlogic_error@std@@|.?AVexception@std@@|") &&
                                   seq(C.what, "bad arg") && C.copy_ok && C.unwind_ok && C.col_ok);
    check("xbad_alloc", try_call(t_xalloc, NULL) == 1 && seq(C.names, ".?AVbad_alloc@std@@|.?AVexception@std@@|") &&
                            seq(C.what, "bad allocation") && C.copy_ok && C.unwind_ok);
    check("xbad_function_call", try_call(t_xfcall, NULL) == 1 &&
                                    seq(C.names, ".?AVbad_function_call@std@@|.?AVexception@std@@|") &&
                                    seq(C.what, "bad function call") && C.copy_ok);

    /* system_error: errc value, generic category */
    check("throw_cpp_error", try_call(t_cpperr, (void *)1) == 1 &&
                                 seq(C.names, ".?AVsystem_error@std@@|.?AVruntime_error@std@@|.?AVexception@std@@|") &&
                                 seq(C.what, "invalid argument: invalid argument") && C.val == 22);
    check("syserror_category", C.catname && seq(C.catname, "generic") && C.catmsg && seq(C.catmsg, "invalid argument"));
    check("throw_cpp_error_copy", C.copy_ok && C.unwind_ok && C.col_ok);
    check("throw_c_error_busy", try_call(t_cerr, (void *)3) == 1 && C.val == 16 &&
                                    seq(C.what, "device or resource busy: device or resource busy"));
    check("throw_c_error_nomem", try_call(t_cerr, (void *)1) == 1 && C.val == 11);
    check("throw_c_error_error", try_call(t_cerr, (void *)4) == 1 && C.val == 22);
    check("no_pending_leak", try_call(t_nothing, NULL) == 0);

    check("syserror_map", seq(Syserror_map(22), "invalid argument") && seq(Syserror_map(2), "no such file or directory") &&
                              seq(Syserror_map(9999), "unknown error"));
    check("uncaught_false", uncaught_exception() == 0);
    check("set_new_handler", set_new_handler(h1) == NULL && set_new_handler(NULL) == h1);
}

/* ---- streams ------------------------------------------------------------------------------------------ */
typedef struct {
    void **vptr;
    char *gfirst, *pfirst, **igfirst, **ipfirst;
    char *gnext, *pnext, **ignext, **ipnext;
    int gcount, pcount;
    int *igcount, *ipcount;
    void *plocale;
} sb_t;

static char sbmem[104] __attribute__((aligned(16)));
static char putbuf[256];
static void *sb_vt[15];
#define SBX ((sb_t *)sbmem)

static void *WINAPI my_dtor(void *p, unsigned f) { sb_dtor(p); return p; }

static void init_sb(void)
{
    sb_ctor(sbmem);
    sb_vt[0] = (void *)my_dtor;
    sb_vt[1] = (void *)sb_Lock;
    sb_vt[2] = (void *)sb_Unlock;
    sb_vt[3] = (void *)sb_overflow;
    sb_vt[4] = (void *)sb_pbackfail;
    sb_vt[5] = (void *)sb_showmanyc;
    sb_vt[6] = (void *)sb_underflow;
    sb_vt[7] = (void *)sb_uflow;
    sb_vt[8] = (void *)sb_xsgetn;
    sb_vt[9] = (void *)sb_xsputn;
    sb_vt[10] = (void *)sb_seekoff;
    sb_vt[11] = (void *)sb_seekpos;
    sb_vt[12] = (void *)sb_setbuf;
    sb_vt[13] = (void *)sb_sync;
    sb_vt[14] = (void *)sb_imbue;
    *(void ***)sbmem = sb_vt;
}

/* what the header's inline setp()/setg() do */
static void set_put_area(void)
{
    memset(putbuf, 0, sizeof putbuf);
    *SBX->ipfirst = putbuf;
    *SBX->ipnext = putbuf;
    *SBX->ipcount = (int)sizeof putbuf;
}
static void set_get_area(const char *s)
{
    int n = (int)slen(s);
    *SBX->igfirst = (char *)s;
    *SBX->ignext = (char *)s;
    *SBX->igcount = n;
}
/* the characters written so far, as a string; the put area is reset */
static const char *taken(void)
{
    static char r[256];
    int n = (int)(sb_pptr(sbmem) - putbuf);
    memcpy(r, putbuf, (size_t)n);
    r[n] = 0;
    set_put_area();
    return r;
}
static int took(const char *expect)
{
    const char *got = taken();
    int ok = seq(got, expect);
    if (!ok) { put("  expected '"); put(expect); put("' got '"); put(got); put("'\n"); }
    return ok;
}

static char osmem[128] __attribute__((aligned(16)));
static char iomem[160] __attribute__((aligned(16)));
#define FL(ios) (*(int *)((char *)(ios) + 24))
#define ST(ios) (*(int *)((char *)(ios) + 16))
#define EXC(ios) (*(int *)((char *)(ios) + 20))
#define PREC(ios) (*(long long *)((char *)(ios) + 32))
#define FILL(ios) (*(char *)((char *)(ios) + 88))

static void *WINAPI my_hex(void *ios) { FL(ios) = (FL(ios) & ~0xe00) | 0x800; return ios; }
static void t_setfail(void *ios) { ios_setstate(ios, 2, 0); }

static void test_streams(void)
{
    init_sb();
    check("sb_indirection_pointers", SBX->igfirst == &SBX->gfirst && SBX->ipfirst == &SBX->pfirst &&
                                         SBX->ignext == &SBX->gnext && SBX->ipnext == &SBX->pnext &&
                                         SBX->igcount == &SBX->gcount && SBX->ipcount == &SBX->pcount);
    check("sb_locale_slot", SBX->plocale != NULL && *(void ***)sbmem == sb_vt);
    check("badoff", BADOFF == -1);

    /* streambuf: put area through sputc/sputn, get area through gptr/gbump */
    set_put_area();
    check("sputc", sb_sputc(sbmem, 'Q') == 'Q' && sb_pptr(sbmem) == putbuf + 1 && SBX->pcount == 255);
    check("sputn", sb_sputn(sbmem, "abc", 3) == 3 && took("Qabc"));
    *SBX->ipcount = 2; /* only room for two more characters: the third goes to overflow() = EOF */
    check("sputn_overflow", sb_sputn(sbmem, "wxyz", 4) == 2 && took("wx"));
    set_get_area("hello");
    sb_gbump(sbmem, 2);
    check("gptr_gbump", *sb_gptr(sbmem) == 'l' && SBX->gcount == 3);
    char fp[24];
    memset(fp, 0, sizeof fp);
    check("seekoff_default", sb_seekoff(sbmem, fp, 0, 0, 3) == fp && *(long long *)fp == -1);
    check("sync_default", sb_sync(sbmem) == 0 && sb_underflow(sbmem) == -1 && sb_overflow(sbmem, 'x') == -1);

    /* ostream with its own basic_ios (virt_init = 1) */
    memset(osmem, 0x5a, sizeof osmem);
    void *os = osmem;
    void *ios = osmem + 8;
    set_put_area();
    check("os_ctor_returns_this", os_ctor(os, sbmem, 0, 1) == os);
    check("os_vbtable", (*(int **)os)[1] == 8);
    check("ios_layout", ios_good(ios) && FL(ios) == 0x201 && PREC(ios) == 6 && FILL(ios) == ' ' &&
                            *(void **)(osmem + 8 + 72) == sbmem && ios_flags(ios) == 0x201);
    check("os_int", os_int(os, -42) == os && took("-42"));
    check("os_int_min", os_int(os, (int)0x80000000) == os && took("-2147483648"));
    check("os_uint", os_uint(os, 4000000000u) == os && took("4000000000"));
    check("os_ulong", os_ulong(os, 4000000000ul) == os && took("4000000000"));
    check("os_ullong", os_ullong(os, 18446744073709551615ull) == os && took("18446744073709551615"));
    check("os_ushort", os_ushort(os, 65535) == os && took("65535"));
    FL(ios) = 0x201 | 0x20; /* showpos */
    os_int(os, 5);
    os_uint(os, 5);
    check("showpos", took("+55"));
    FL(ios) = (0x1 | 0x800);
    os_int(os, 255);
    check("hex", took("ff"));
    FL(ios) |= 0x8; /* showbase */
    os_int(os, 255);
    os_int(os, 0);
    check("hex_showbase", took("0xff0"));
    FL(ios) |= 0x4; /* uppercase */
    os_int(os, -1);
    check("hex_upper_negative", took("0XFFFFFFFF"));
    FL(ios) = (0x1 | 0x400 | 0x8);
    os_int(os, 8);
    check("oct_showbase", took("010"));
    FL(ios) = 0x201;
    ios_width_set(ios, 8);
    check("width_get", ios_width_get(ios) == 8);
    os_int(os, 42);
    check("width_right", took("      42") && ios_width_get(ios) == 0);
    FL(ios) = 0x201 | 0x40;
    ios_width_set(ios, 6);
    os_int(os, 42);
    check("width_left", took("42    "));
    FL(ios) = 0x201 | 0x100;
    ios_width_set(ios, 6);
    os_int(os, -42);
    check("width_internal", took("-   42"));
    FL(ios) = 0x201;
    FILL(ios) = '*';
    ios_width_set(ios, 5);
    os_int(os, 7);
    check("fill_char", took("****7"));
    FILL(ios) = ' ';
    os_double(os, 3.5);
    os_put(os, ' ');
    os_double(os, 1e10);
    os_put(os, ' ');
    os_double(os, 123456789.0);
    os_put(os, ' ');
    os_double(os, 0.0001);
    check("double_general", took("3.5 1e+10 1.23457e+08 0.0001"));
    FL(ios) = 0x201 | 0x2000; /* fixed */
    PREC(ios) = 2;
    os_double(os, 3.14159);
    os_put(os, ' ');
    PREC(ios) = 6;
    os_double(os, 2.5);
    check("double_fixed", took("3.14 2.500000"));
    FL(ios) = 0x201 | 0x1000; /* scientific */
    PREC(ios) = 3;
    os_double(os, 12345.678);
    check("double_scientific", took("1.235e+04"));
    FL(ios) = 0x201 | 0x10; /* showpoint */
    PREC(ios) = 6;
    os_double(os, 2.0);
    check("double_showpoint", took("2.00000"));
    FL(ios) = 0x201;
    ios_width_set(ios, 9);
    os_double(os, -1.5);
    check("double_width", took("     -1.5"));
    os_manip(os, my_hex);
    os_int(os, 255);
    check("manipulator", (FL(ios) & 0xe00) == 0x800 && took("ff"));
    FL(ios) = 0x201;
    os_put(os, 'Z');
    check("put_flush", os_flush(os) == os && took("Z"));
    FL(ios) = 0x201 | 0x2; /* unitbuf: _Osfx flushes through sync() */
    os_Osfx(os);
    check("osfx", ios_good(ios));
    FL(ios) = 0x201;

    /* state: a failed stream writes nothing and sets failbit; exceptions are real C++ exceptions */
    ios_setstate(ios, 4, 0);
    check("setstate_bad", !ios_good(ios) && (ST(ios) & 4));
    os_int(os, 5);
    check("failed_stream_silent", took("") && ST(ios) == 4); /* the STL sentry does not add failbit */
    ST(ios) = 0;
    EXC(ios) = 2;
    check("failbit_throws", try_call(t_setfail, ios) == 1 &&
                                seq(C.names, ".?AVfailure@ios_base@std@@|.?AVsystem_error@std@@|.?AVruntime_error@std@@|.?AVexception@std@@|") &&
                                seq(C.what, "ios_base::failbit set: iostream error") && C.copy_ok && C.unwind_ok &&
                                C.col_ok && (ST(ios) & 2) && C.val == 1 && seq(C.catname, "iostream"));
    EXC(ios) = 0;
    ST(ios) = 0;
    *SBX->ipcount = 0; /* a put area with no room: overflow() fails */
    os_int(os, 5);
    check("overflow_sets_badbit", (ST(ios) & 4) != 0);
    ST(ios) = 0;
    set_put_area();
    ios_dtor(ios);
    check("ios_dtor_clears_locale", *(void **)(osmem + 8 + 64) == NULL);

    /* iostream: istream part at 0, ostream part at 16, shared basic_ios at 24 */
    memset(iomem, 0x5a, sizeof iomem);
    void *io = iomem;
    void *iios = iomem + 24;
    check("iostr_ctor", iostr_ctor(io, sbmem, 1) == io && (*(int **)io)[1] == 24 && (*(int **)(iomem + 16))[1] == 8);
    check("iostr_state", ios_good(iios) && *(void **)(iomem + 24 + 72) == sbmem && FL(iios) == 0x201 &&
                             *(long long *)(iomem + 8) == 0);
    set_get_area("3.25 -1e3 abc\nsecond line\nxx");
    double d = 0;
    check("is_double", is_double(io, &d) == io && d == 3.25 && ios_good(iios));
    check("is_double_exp", is_double(io, &d) == io && d == -1000.0 && ios_good(iios));
    check("peek", is_peek(io) == ' ' && is_get(io) == ' ' && is_peek(io) == 'a');
    char line[32];
    check("get_str", is_get_str(io, line, 16) == io && seq(line, "abc") && *(long long *)(iomem + 8) == 3 && is_get(io) == '\n');
    check("get_str_limit", is_get_str(io, line, 6) == io && seq(line, "secon") && *(long long *)(iomem + 8) == 5);
    is_double(io, &d);
    check("is_double_fail", !ios_good(iios) && (ST(iios) & 2));
    ST(iios) = 0;
    set_get_area("17 -3 0x1F");
    FL(iios) = 0x1; /* skipws only: the base comes from the prefix */
    int iv = 0;
    is_int(io, &iv);
    check("is_int_dec", iv == 17 && ios_good(iios));
    is_int(io, &iv);
    check("is_int_neg", iv == -3);
    is_int(io, &iv);
    check("is_int_hex_prefix", iv == 31 && (ST(iios) & 1) && !(ST(iios) & 2));
    check("peek_eof", is_peek(io) == -1 && (ST(iios) & 2));
    ST(iios) = 0;
    FL(iios) = 0x201;
    set_put_area();
    os_int(iomem + 16, 77);
    check("iostream_write_side", took("77") && ios_good(iios));
    iostr_dtor(io);
    ios_dtor(iios);

    /* a basic_ios on its own: the vftables are data exports with a callable destructor */
    static char bi[96];
    check("ios_ctor", ios_ctor(bi) == bi && *(void ***)bi == (void **)&vt_basic_ios);
    void *(*sdd)(void *, unsigned) = (void *(*)(void *, unsigned))(*(void ***)bi)[0];
    check("vftable_dtor_slot", sdd(bi, 0) == bi);
    static char ib[72];
    Ios_base_dtor(ib);
    check("ios_base_vftable", ((void **)&vt_ios_base)[0] != NULL);
}

/* ---- regressions: sentries, extraction, exports, queued exceptions ---------------------------------- */
static void *seen_by_manip;
static void *WINAPI my_manip_is(void *is) { seen_by_manip = is; return (void *)0x1234; }
static void t_setexc(void *ios) { ios_exc_set(ios, 2); }
static int t_int_target;
static void t_isint(void *io) { is_int(io, &t_int_target); } /* a tail call: no frame of its own */

static char nested_names[320];
static int nested_hit;
static void WINAPI my_unlock_nested(void *sb)
{
    /* program code run from the sentry's unlock: it calls throwing entry points of its own */
    nested_hit = try_call(t_xalloc, NULL) == 1;
    memcpy(nested_names, C.names, sizeof nested_names);
}

static void test_regressions(void)
{
    init_sb();
    memset(iomem, 0x5a, sizeof iomem);
    void *io = iomem, *iios = iomem + 24;
    iostr_ctor(io, sbmem, 1);

    /* peek() and ignore() at the end of a good stream: eofbit only */
    set_get_area("");
    check("peek_eof_only_eofbit", is_peek(io) == -1 && ST(iios) == 1);
    ST(iios) = 0;
    set_get_area("");
    is_ignore(io, 1, -1);
    check("ignore_eof_only_eofbit", ST(iios) == 1 && *(long long *)(iomem + 8) == 0);
    ST(iios) = 0;
    set_get_area("ab");
    is_ignore(io, 1, -1);
    check("ignore_one", ST(iios) == 0 && *(long long *)(iomem + 8) == 1 && is_peek(io) == 'b' && ST(iios) == 0);

    /* extraction: a failed sentry leaves a float alone */
    float f = 1.5f;
    ST(iios) = 4;
    set_get_area("9.5 ");
    is_float(io, &f);
    check("float_failed_sentry_unchanged", f == 1.5f);
    ST(iios) = 0;
    is_float(io, &f);
    check("float_extracts", f == 9.5f && ST(iios) == 0);

    /* unsigned extraction of negative numbers wraps like MSVC; out-of-range magnitudes fail */
    unsigned u = 0;
    unsigned short us = 0;
    unsigned long long ull = 0;
    set_get_area("-5 ");
    is_uint(io, &u);
    check("uint_negative_wraps", u == 4294967291u && ST(iios) == 0);
    set_get_area("4294967295 ");
    is_uint(io, &u);
    check("uint_max", u == 4294967295u && ST(iios) == 0);
    set_get_area("4294967296 ");
    is_uint(io, &u);
    check("uint_overflow_fails", (ST(iios) & 2) != 0);
    ST(iios) = 0;
    set_get_area("-5 ");
    is_ushort(io, &us);
    check("ushort_negative_wraps", us == 65531 && ST(iios) == 0);
    set_get_area("65535 ");
    is_ushort(io, &us);
    check("ushort_max", us == 65535 && ST(iios) == 0);
    set_get_area("70000 ");
    is_ushort(io, &us);
    check("ushort_overflow_fails", (ST(iios) & 2) != 0 && us == 65535);
    ST(iios) = 0;
    set_get_area("-1 ");
    is_ullong(io, &ull);
    check("ullong_negative_wraps", ull == 18446744073709551615ull && ST(iios) == 0);

    /* istream manipulator overload: pf(*this), its result is returned */
    seen_by_manip = NULL;
    check("istream_manip", is_manip(io, my_manip_is) == (void *)0x1234 && seen_by_manip == io);

    /* ios_base::exceptions(mask) re-checks the state and throws ios_base::failure */
    ST(iios) = 0;
    set_get_area("");
    ios_exc_set(iios, 2);
    check("exceptions_set_no_throw", EXC(iios) == 2 && ST(iios) == 0);
    ST(iios) = 2;
    check("exceptions_set_throws", try_call(t_setexc, iios) == 1 &&
                                       seq(C.names, ".?AVfailure@ios_base@std@@|.?AVsystem_error@std@@|.?AVruntime_error@std@@|.?AVexception@std@@|") &&
                                       seq(C.what, "ios_base::failbit set: iostream error"));
    EXC(iios) = 0;
    ST(iios) = 0;

    /* _Pninc: advance the put pointer, return the old one */
    set_put_area();
    char *pp = sb_Pninc(sbmem);
    check("sb_Pninc", pp == putbuf && sb_pptr(sbmem) == putbuf + 1 && SBX->pcount == 255);
    set_put_area();

    /* a queued ios_base::failure is not raised early by throwing calls made from the streambuf's unlock */
    sb_vt[2] = (void *)my_unlock_nested;
    EXC(iios) = 2;
    set_get_area("abc");
    nested_hit = 0;
    nested_names[0] = 0;
    int raised = try_call(t_isint, io);
    check("nested_call_keeps_own_exception", nested_hit && seq(nested_names, ".?AVbad_alloc@std@@|.?AVexception@std@@|"));
    check("queued_exception_survives_unlock", raised == 1 &&
                                                  seq(C.names, ".?AVfailure@ios_base@std@@|.?AVsystem_error@std@@|.?AVruntime_error@std@@|.?AVexception@std@@|"));
    sb_vt[2] = (void *)sb_Unlock;
    EXC(iios) = 0;
    ST(iios) = 0;

    /* the istream/ostream base-object destructors exist and are harmless */
    is_dtor(io);
    os_dtor(io);
    check("stream_dtors_callable", *(void **)(iomem + 24 + 72) == sbmem);
    iostr_dtor(io);
    ios_dtor(iios);
}

void entry(void)
{
    out = GetStdHandle(STD_OUTPUT_HANDLE);
    test_threads();
    test_exceptions();
    test_streams();
    test_regressions();
    put("failures=");
    putu((unsigned)fails);
    put("\n");
    ExitProcess(fails ? 1 : 0);
}
