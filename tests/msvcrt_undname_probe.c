/* Regression probe for runtime/msvcrt_undname.c and runtime/msvcrt_cxx.c: __unDName on a table of
 * MSVC-decorated names, type_info support (__std_type_info_name / _compare), the classic
 * std::exception members of msvcrt.dll, operator new / delete with the new handler and the
 * std::bad_alloc throw, the old CRT's __pioinfo / __badioinfo tables, _XcptFilter and a few
 * msvcrt.dll names that must resolve. Everything exotic is looked up with GetProcAddress on
 * "msvcrt.dll" / "vcruntime140.dll" (one runtime namespace for all CRT flavours), the way a
 * dbghelp-style DLL would reach it. Prints "msvcrt_undname: fails=N". */
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

static int fails, checks;

#define CHECK(c)                                                                                         \
    do {                                                                                                 \
        checks++;                                                                                        \
        if (!(c)) {                                                                                      \
            fails++;                                                                                     \
            printf("FAIL line %d: %s\n", __LINE__, #c);                                                  \
        }                                                                                                \
    } while (0)

static FARPROC crt(const char *name)
{
    static HMODULE m;
    if (!m)
        m = LoadLibraryA("msvcrt.dll");
    return m ? GetProcAddress(m, name) : NULL;
}

/* ---- __unDName ----------------------------------------------------------------------------- */

typedef char *(__cdecl *undname_fn)(char *buf, const char *name, int len, void *(__cdecl *alloc)(size_t),
                                    void(__cdecl *fr)(void *), unsigned short flags);

static void *__cdecl my_alloc(size_t n)
{
    return malloc(n);
}

static void __cdecl my_free(void *p)
{
    free(p);
}

struct und_case {
    const char *mangled;
    unsigned short flags;
    const char *expect; /* NULL: not decodable */
};

static const struct und_case und_table[] = {
    /* free functions and calling conventions of x64 */
    {"?foo@@YAXXZ", 0, "void __cdecl foo(void)"},
    {"?bar@@YAHHH@Z", 0, "int __cdecl bar(int,int)"},
    {"?f@@YAXPEBD@Z", 0, "void __cdecl f(char const * __ptr64)"},
    /* a pointer to a const pointer: the const belongs to the inner star and is printed once */
    {"?f@@YAXPEBQEBD@Z", 0, "void __cdecl f(char const * __ptr64 const * __ptr64)"},
    {"?f@@YAXPEBQEAH@Z", 0, "void __cdecl f(int * __ptr64 const * __ptr64)"},
    {"?ff@@YAP6AHH@ZH@Z", 0, "int (__cdecl*__cdecl ff(int))(int)"}, /* function returning a function pointer */
    {"?f@@YAXPEBD0@Z", 0, "void __cdecl f(char const * __ptr64,char const * __ptr64)"}, /* argument back-reference */
    {"?pl@@YAHPEBDZZ", 0, "int __cdecl pl(char const * __ptr64,...)"},
    {"?g@@YAHPEAPEAD@Z", 0, "int __cdecl g(char * __ptr64 * __ptr64)"},
    {"?f@@YAXP6AXH@Z@Z", 0, "void __cdecl f(void (__cdecl*)(int))"},
    {"?e@@YAXW4Color@@@Z", 0, "void __cdecl e(enum Color)"},
    {"?s@@YAXAEBUBar@@@Z", 0, "void __cdecl s(struct Bar const & __ptr64)"},
    {"?r@@YAX$$QEAH@Z", 0, "void __cdecl r(int && __ptr64)"},
    {"?u@@YAX_N_K_J_W@Z", 0, "void __cdecl u(bool,unsigned __int64,__int64,wchar_t)"},
    {"?f@?A0x12345678@@YAXXZ", 0, "void __cdecl `anonymous namespace'::f(void)"},
    /* members */
    {"??0Foo@@QEAA@XZ", 0, "public: __cdecl Foo::Foo(void) __ptr64"},
    {"??1Foo@@UEAA@XZ", 0, "public: virtual __cdecl Foo::~Foo(void) __ptr64"},
    {"?get@Foo@@QEBAHXZ", 0, "public: int __cdecl Foo::get(void)const __ptr64"},
    {"?h@Foo@@SAHH@Z", 0, "public: static int __cdecl Foo::h(int)"},
    {"?f@Inner@Outer@ns@@QEAAXXZ", 0, "public: void __cdecl ns::Outer::Inner::f(void) __ptr64"},
    {"?p@Foo@@AEAAXXZ", 0, "private: void __cdecl Foo::p(void) __ptr64"},
    {"?q@Foo@@IEAAXXZ", 0, "protected: void __cdecl Foo::q(void) __ptr64"},
    {"?v@Foo@@UEAAXXZ", 0, "public: virtual void __cdecl Foo::v(void) __ptr64"},
    {"??HFoo@@QEAA?AV0@AEBV0@@Z", 0, "public: class Foo __cdecl Foo::operator+(class Foo const & __ptr64) __ptr64"},
    {"??4Foo@@QEAAAEAV0@AEBV0@@Z", 0,
     "public: class Foo & __ptr64 __cdecl Foo::operator=(class Foo const & __ptr64) __ptr64"},
    {"??BFoo@@QEAAHXZ", 0, "public: __cdecl Foo::operator int(void) __ptr64"},
    {"??_GFoo@@UEAAPEAXI@Z", 0,
     "public: virtual void * __ptr64 __cdecl Foo::`scalar deleting destructor'(unsigned int) __ptr64"},
    /* operators new / delete */
    {"??2@YAPEAX_K@Z", 0, "void * __ptr64 __cdecl operator new(unsigned __int64)"},
    {"??3@YAXPEAX@Z", 0, "void __cdecl operator delete(void * __ptr64)"},
    {"??_U@YAPEAX_K@Z", 0, "void * __ptr64 __cdecl operator new[](unsigned __int64)"},
    {"??_V@YAXPEAX@Z", 0, "void __cdecl operator delete[](void * __ptr64)"},
    /* data */
    {"?x@@3HA", 0, "int x"},
    {"?x@ns@@3HA", 0, "int ns::x"},
    {"?s@Foo@@2HA", 0, "public: static int Foo::s"},
    {"?v@@3PEAHEA", 0, "int * __ptr64 v"},
    {"?a@@3Y0BA@HA", 0, "int a[16]"},
    {"?c@@3HB", 0, "int const c"},
    /* special symbols and RTTI */
    {"??_7Foo@@6B@", 0, "const Foo::`vftable'"},
    {"??_R0?AVFoo@@@8", 0, "class Foo `RTTI Type Descriptor'"},
    {"??_R4Foo@@6B@", 0, "const Foo::`RTTI Complete Object Locator'"},
    {"??_R3Foo@@8", 0, "Foo::`RTTI Class Hierarchy Descriptor'"},
    /* templates */
    {"??$max@H@@YAHHH@Z", 0, "int __cdecl max<int>(int,int)"},
    {"?x@@3V?$Foo@$00@@A", 0, "class Foo<1> x"},
    {"?AV?$vector@HV?$allocator@H@std@@@std@@", 0x2800, "class std::vector<int,class std::allocator<int> >"},
    {"?f@@YA?AV?$basic_string@DU?$char_traits@D@std@@V?$allocator@D@2@@std@@XZ", 0,
     "class std::basic_string<char,struct std::char_traits<char>,class std::allocator<char> > __cdecl f(void)"},
    /* type names as type_info stores them */
    {"?AVFoo@@", 0x2800, "class Foo"},
    {"?AUBar@@", 0x2800, "struct Bar"},
    {"?AW4Color@@", 0x2800, "enum Color"},
    {"?AV?$Pair@HM@ns@@", 0x2800, "class ns::Pair<int,float>"},
    {"PEAH", 0x2800, "int * __ptr64"},
    {"H", 0x2800, "int"},
    /* flags */
    {"?get@Foo@@QEBAHXZ", 0x1000, "Foo::get"},
    {"??1Foo@@UEAA@XZ", 0x1000, "Foo::~Foo"},
    {"?get@Foo@@QEBAHXZ", 0x0080, "int __cdecl Foo::get(void)const __ptr64"},
    {"?get@Foo@@QEBAHXZ", 0x0002, "public: int Foo::get(void)const"},
    {"?get@Foo@@QEBAHXZ", 0x0004, "public: __cdecl Foo::get(void)const __ptr64"},
    {"?get@Foo@@QEBAHXZ", 0x0060, "public: int __cdecl Foo::get(void)"},
    {"?AVFoo@@", 0xa800, "Foo"}, /* UNDNAME_NO_COMPLEX_TYPE drops the class keyword */
    /* not decodable */
    {"not a decorated name", 0, NULL},
    {"?@#", 0, NULL},
    {"?foo@@YAX", 0, NULL},
    /* truncated inside an encoding: stops at the terminator, no output */
    {"?f@@YAXP", 0, NULL},
    {"?f@@YAXPE", 0, NULL},
    {"?f@@YAX_", 0, NULL},
    {"?f@@YA?", 0, NULL},
    {"?f@@YA?A", 0, NULL},
    {"?f@@YAX$$C", 0, NULL},
    {"?f@@Y", 0, NULL},
    {"?f@@QEAA", 0, NULL},
    {"?f@@QEA", 0, NULL},
    {"?x@@3H", 0, NULL},
    {"??_7Foo@@6", 0, NULL},
    {"??_", 0, NULL},
    {"?", 0, NULL},
};

static void test_undname(void)
{
    undname_fn und = (undname_fn)crt("__unDName");
    CHECK(und != NULL);
    if (!und)
        return;
    for (size_t i = 0; i < sizeof und_table / sizeof *und_table; i++) {
        const struct und_case *c = &und_table[i];
        char *r = und(NULL, c->mangled, 0, my_alloc, my_free, c->flags);
        int ok = c->expect ? (r && !strcmp(r, c->expect)) : r == NULL;
        checks++;
        if (!ok) {
            fails++;
            printf("FAIL undname %s (flags 0x%x)\n  expected: %s\n  got:      %s\n", c->mangled, c->flags,
                   c->expect ? c->expect : "(null)", r ? r : "(null)");
        }
        free(r);
    }
    /* into a caller buffer: copied, cut to buflen - 1 */
    char buf[16];
    char *r = und(buf, "?bar@@YAHHH@Z", sizeof buf, NULL, NULL, 0);
    CHECK(r == buf && !strcmp(buf, "int __cdecl bar"));
    char big[64];
    r = und(big, "?bar@@YAHHH@Z", sizeof big, NULL, NULL, 0);
    CHECK(r == big && !strcmp(big, "int __cdecl bar(int,int)"));
    CHECK(und(NULL, "?foo@@YAXXZ", 0, NULL, NULL, 0) == NULL); /* no allocator, no buffer */
    /* every prefix of valid names, in exact-size copies, must be handled without reading past the NUL */
    static const char *const whole[] = {"?f@@YAXPEBQEBD@Z", "??_7Foo@@6B@", "?get@Foo@@QEBAHXZ", "??HFoo@@QEAA?AV0@AEBV0@@Z",
                                        "?x@@3PEAHEA", "?f@@YAX$$CBH@Z", "?m@@YAXP8Foo@@EBAXXZ@Z"};
    for (size_t i = 0; i < sizeof whole / sizeof *whole; i++)
        for (size_t l = 0; l <= strlen(whole[i]); l++) {
            char *p = malloc(l + 1);
            memcpy(p, whole[i], l);
            p[l] = 0;
            free(und(NULL, p, 0, my_alloc, my_free, 0));
            free(p);
        }
    /* back-references copy their argument: nested templates that repeat an argument grow exponentially;
     * the output is capped and the name is rejected (like any undecodable name) instead of eating memory */
    {
        char t[512] = "V?$B@H@@", tmp[1024], name[1024];
        for (int depth = 1; depth <= 22; depth++) {
            snprintf(tmp, sizeof tmp, "V?$A@%s0@@", t);
            strcpy(t, tmp);
            if (depth == 2 || depth == 22) {
                snprintf(name, sizeof name, "?f@@YAX%s@Z", t);
                char *r = und(NULL, name, 0, my_alloc, my_free, 0);
                if (depth == 2) /* small: decoded, with the repeated argument */
                    CHECK(r && strstr(r, "class A<class A<class B<int>,class B<int> >,class A<class B<int>,class B<int> > >"));
                else /* 2^22 copies of the argument: refused */
                    CHECK(r == NULL);
                free(r);
            }
        }
    }
}

/* ---- type_info ------------------------------------------------------------------------------- */

struct type_info_obj {
    void *vtable;
    const char *undecorated; /* __std_type_info_data starts here */
    char decorated[64]; /* the longest name used is 40 characters: keep room for the NUL */
};

struct ti_node {
    void *mem;
    struct ti_node *next;
};

static void test_type_info(void)
{
    HMODULE vc = LoadLibraryA("vcruntime140.dll");
    typedef const char *(__cdecl * name_fn)(void *data, struct ti_node *root);
    typedef int(__cdecl * cmp_fn)(const void *a, const void *b);
    name_fn name = vc ? (name_fn)GetProcAddress(vc, "__std_type_info_name") : NULL;
    cmp_fn cmp = vc ? (cmp_fn)GetProcAddress(vc, "__std_type_info_compare") : NULL;
    CHECK(name && cmp);
    if (!name || !cmp)
        return;
    struct type_info_obj a = {NULL, NULL, ".?AVFoo@@"};
    struct type_info_obj a2 = {NULL, NULL, ".?AVFoo@@"};
    struct type_info_obj b = {NULL, NULL, ".?AU?$Pair@HM@ns@@"};
    struct type_info_obj c = {NULL, NULL, ".H"};
    struct type_info_obj d = {NULL, NULL, ".?AV?$vector@HV?$allocator@H@std@@@std@@"};
    struct ti_node root = {NULL, NULL};

    const char *n1 = name(&a.undecorated, &root);
    CHECK(n1 && !strcmp(n1, "class Foo"));
    CHECK(a.undecorated == n1);                       /* cached in the object */
    CHECK(name(&a.undecorated, &root) == n1);         /* a second call returns the same text */
    CHECK(root.next && root.next->mem == (void *)n1); /* and the block hangs on the root node */
    const char *n2 = name(&b.undecorated, &root);
    CHECK(n2 && !strcmp(n2, "struct ns::Pair<int,float>"));
    CHECK(root.next && root.next->mem == (void *)n2 && root.next->next && root.next->next->mem == (void *)n1);
    const char *n3 = name(&c.undecorated, &root);
    CHECK(n3 && !strcmp(n3, "int"));
    const char *n4 = name(&d.undecorated, &root);
    CHECK(n4 && !strcmp(n4, "class std::vector<int,class std::allocator<int> >"));
    struct type_info_obj bad = {NULL, NULL, ".?garbage"};
    const char *nb = name(&bad.undecorated, &root);
    CHECK(nb && !strcmp(nb, "?garbage")); /* not decodable: the decorated text without the dot */

    CHECK(cmp(&a.undecorated, &a.undecorated) == 0);
    CHECK(cmp(&a.undecorated, &a2.undecorated) == 0);
    CHECK(cmp(&a.undecorated, &b.undecorated) != 0);
    CHECK((cmp(&a.undecorated, &b.undecorated) < 0) == (cmp(&b.undecorated, &a.undecorated) > 0));
    FARPROC dtor = crt("??1type_info@@UEAA@XZ");
    CHECK(dtor != NULL);
    if (dtor) {
        ((void(__cdecl *)(void *))dtor)(&a);
        CHECK(a.undecorated == n1); /* the cached name is not released by the destructor */
    }
}

/* ---- std::exception ---------------------------------------------------------------------------- */

typedef void *(__cdecl *exc_ctor_fn)(void *self, const char *const *what, int no_copy);
typedef void *(__cdecl *exc_copy_fn)(void *self, const void *from);
typedef void(__cdecl *exc_dtor_fn)(void *self);
typedef const char *(__cdecl *exc_what_fn)(const void *self);

static void test_exception(void)
{
    exc_ctor_fn ctor = (exc_ctor_fn)crt("??0exception@@QEAA@AEBQEBDH@Z");
    exc_copy_fn copy = (exc_copy_fn)crt("??0exception@@QEAA@AEBV0@@Z");
    exc_dtor_fn dtor = (exc_dtor_fn)crt("??1exception@@UEAA@XZ");
    exc_what_fn what = (exc_what_fn)crt("?what@exception@@UEBAPEBDXZ");
    CHECK(ctor && copy && dtor && what);
    if (!ctor || !copy || !dtor || !what)
        return;
    void *e1[3], *e2[3], *e3[3];
    char msg[] = "boom";
    const char *m = msg;
    CHECK(ctor(e1, &m, 0) == e1);
    const char *w = what(e1);
    CHECK(w && !strcmp(w, "boom") && w != msg); /* copied */
    msg[0] = 'X';
    CHECK(!strcmp(what(e1), "boom"));           /* the copy does not follow the original */
    CHECK(copy(e2, e1) == e2);
    CHECK(!strcmp(what(e2), "boom") && what(e2) != what(e1)); /* a copy of a copy owns its text */
    /* virtual calls through the object's vtable: slot 1 is what(), slot 0 the scalar deleting dtor */
    void **vt = (void **)e1[0];
    CHECK(vt && ((const char *(__cdecl *)(void *))vt[1])(e1) == what(e1));
    dtor(e1);
    dtor(e2);
    static const char fixed[] = "static text";
    m = fixed;
    ctor(e3, &m, 1); /* no_copy: the pointer is kept */
    CHECK(what(e3) == fixed);
    dtor(e3);
    m = NULL;
    ctor(e3, &m, 0);
    CHECK(!strcmp(what(e3), "Unknown exception"));
    dtor(e3);
}

/* ---- operator new / delete ----------------------------------------------------------------------- */

static volatile int nh_calls;
static volatile int nh_stop_after;

static int __cdecl new_handler(size_t n)
{
    return ++nh_calls < nh_stop_after; /* retry until the limit, then give up */
}

static struct {
    ULONG_PTR params[4];
    DWORD code;
    char type_name[40];
} caught;

static LONG WINAPI catch_cxx(EXCEPTION_POINTERS *ep)
{
    EXCEPTION_RECORD *r = ep->ExceptionRecord;
    if (r->ExceptionCode != 0xE06D7363)
        return EXCEPTION_CONTINUE_SEARCH;
    caught.code = r->ExceptionCode;
    for (int i = 0; i < 4; i++)
        caught.params[i] = r->ExceptionInformation[i];
    /* walk ThrowInfo -> CatchableTypeArray -> CatchableType -> TypeDescriptor (image-relative) */
    const char *base = (const char *)r->ExceptionInformation[3];
    const int *ti = (const int *)r->ExceptionInformation[2];
    const int *arr = (const int *)(base + ti[3]);
    int n = arr[0];
    caught.type_name[0] = 0;
    char all[40] = "";
    for (int i = 0; i < n && i < 3; i++) {
        const int *ct = (const int *)(base + arr[1 + i]);
        const char *td = base + ct[1];
        if (i == 0)
            snprintf(caught.type_name, sizeof caught.type_name, "%s", td + 16);
        (void)all;
    }
    ExitThread(99);
    return EXCEPTION_CONTINUE_SEARCH;
}

static DWORD WINAPI throwing_new(void *arg)
{
    SetUnhandledExceptionFilter(catch_cxx); /* last word of the thread: the C++ exception has no handler */
    typedef void *(__cdecl * new_fn)(size_t);
    new_fn op_new = (new_fn)crt("??2@YAPEAX_K@Z");
    void *p = op_new((size_t)0x7fffffffff000000ull); /* cannot be satisfied */
    (void)p;
    return 1; /* not reached: the exception ends the thread */
}

static void test_new(void)
{
    typedef void *(__cdecl * new_fn)(size_t);
    typedef void(__cdecl * del_fn)(void *);
    new_fn op_new = (new_fn)crt("??2@YAPEAX_K@Z");
    new_fn op_new_arr = (new_fn)crt("??_U@YAPEAX_K@Z");
    del_fn op_del = (del_fn)crt("??3@YAXPEAX@Z");
    del_fn op_del_arr = (del_fn)crt("??_V@YAXPEAX@Z");
    CHECK(op_new && op_new_arr && op_del && op_del_arr);
    if (!op_new || !op_new_arr || !op_del || !op_del_arr)
        return;
    char *p = op_new(100);
    CHECK(p != NULL);
    memset(p, 0x5a, 100);
    op_del(p);
    p = op_new_arr(1000);
    CHECK(p != NULL);
    memset(p, 0x5a, 1000);
    op_del_arr(p);
    p = op_new(0); /* a zero-size request still yields a unique pointer */
    CHECK(p != NULL);
    op_del(p);
    op_del(NULL);

    /* failure: the new handler runs until it gives up, then std::bad_alloc is thrown */
    typedef void *(__cdecl * snh_fn)(void *);
    snh_fn set_nh = (snh_fn)crt("_set_new_handler");
    CHECK(set_nh != NULL);
    if (!set_nh)
        return;
    nh_calls = 0;
    nh_stop_after = 3;
    set_nh((void *)new_handler);
    HANDLE t = CreateThread(NULL, 0, throwing_new, NULL, 0, NULL);
    DWORD code = 0;
    CHECK(t && WaitForSingleObject(t, 10000) == WAIT_OBJECT_0);
    GetExitCodeThread(t, &code);
    CHECK(code == 99);                       /* ended by the C++ exception */
    CHECK(nh_calls == 3);                    /* handler called for each retry, the third said stop */
    CHECK(caught.code == 0xE06D7363);
    CHECK(caught.params[0] == 0x19930520);   /* MSVC C++ exception magic */
    CHECK(!strcmp(caught.type_name, ".?AVbad_alloc@std@@"));
    const char **obj = (const char **)caught.params[1];
    CHECK(obj && obj[0] && !strcmp(((const char *(__cdecl *)(void *))((void **)obj[0])[1])(obj), "bad allocation"));
    set_nh(NULL);
}

/* ---- lowio tables, signal filter, resolution -------------------------------------------------------- */

static volatile int sig_seen;
static void __cdecl on_segv(int s)
{
    sig_seen = s;
}

static void test_misc(void)
{
    /* __pioinfo: blocks of 32 ioinfo (0x58 bytes), osfile at +8, osfhnd at +0 */
    unsigned char **tab = (unsigned char **)crt("__pioinfo");
    CHECK(tab != NULL && tab[0] != NULL);
    if (tab && tab[0]) {
        CHECK((tab[0][1 * 0x58 + 8] & 1) != 0);                 /* stdout is open */
        CHECK((tab[0][20 * 0x58 + 8] & 1) == 0);                /* fd 20 is not */
        CHECK(*(intptr_t *)(tab[0] + 20 * 0x58) == -1);
        int fd = _open("pioinfo_probe.tmp", _O_CREAT | _O_RDWR | _O_BINARY, 0600);
        CHECK(fd >= 3 && fd < 32);
        if (fd >= 3 && fd < 32) {
            CHECK((tab[0][fd * 0x58 + 8] & 1) != 0);
            intptr_t h = _get_osfhandle(fd);
            CHECK(h != -1 && *(intptr_t *)(tab[0] + fd * 0x58) == h); /* bound once the handle is known */
            _close(fd);
            CHECK((tab[0][fd * 0x58 + 8] & 1) == 0);
            CHECK(*(intptr_t *)(tab[0] + fd * 0x58) == -1);
        }
        remove("pioinfo_probe.tmp");
    }
    unsigned char *bad = (unsigned char *)crt("__badioinfo");
    CHECK(bad != NULL && *(intptr_t *)bad == -1 && (bad[8] & 1) == 0);

    /* _XcptFilter: a signal() handler runs and execution continues; otherwise the search goes on */
    typedef int(__cdecl * xf_fn)(unsigned long, void *);
    xf_fn xf = (xf_fn)crt("_XcptFilter");
    CHECK(xf != NULL);
    if (xf) {
        CHECK(xf(0xC0000005, NULL) == 0); /* no handler yet */
        signal(SIGSEGV, on_segv);
        sig_seen = 0;
        CHECK(xf(0xC0000005, NULL) == -1 && sig_seen == SIGSEGV);
        CHECK(xf(0xC0000005, NULL) == 0); /* the handler was reset to the default */
        CHECK(xf(0xE06D7363, NULL) == 0); /* a C++ exception is not a signal */
    }

    CHECK(crt("__CxxFrameHandler") != NULL && crt("__CxxFrameHandler") == crt("__CxxFrameHandler3"));
    CHECK(crt("?terminate@@YAXXZ") != NULL);
    CHECK(crt("_mbscmp") != NULL && crt("_mbstrlen") != NULL && crt("_memicmp") != NULL);
    typedef int(__cdecl * memicmp_fn)(const void *, const void *, size_t);
    memicmp_fn mi = (memicmp_fn)crt("_memicmp");
    if (mi) {
        CHECK(mi("HELLO", "hello", 5) == 0);
        CHECK(mi("abc", "abd", 3) < 0);
        CHECK(mi("abd", "ABC", 3) > 0);
        CHECK(mi("x", "y", 0) == 0);
        CHECK(mi("Ab", "aB", 2) == 0);
    }
}

int main(void)
{
    test_undname();
    test_type_info();
    test_exception();
    test_new();
    test_misc();
    printf("msvcrt_undname: %d checks, fails=%d\n", checks, fails);
    return fails ? 1 : 0;
}
