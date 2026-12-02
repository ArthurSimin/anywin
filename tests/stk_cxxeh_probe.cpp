// C++ exception handling probe (SuperTuxKart bring-up): MinGW-w64 GCC SEH exceptions, libgcc/libstdc++
// linked statically. Exercises RaiseException dispatch, RtlUnwindEx, RtlCaptureContext and
// _Unwind_Resume. Build: see stk_cxxeh.sh (msvcrt.dll, like the game).
// argv[1] == "uncaught": throws and never catches (std::terminate must end the process cleanly).
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <stdexcept>
#include <string>
#include <windows.h>

static int fails, checks;
#define CHECK(c)                                                                                           \
    do {                                                                                                   \
        checks++;                                                                                          \
        if (!(c)) {                                                                                        \
            fails++;                                                                                       \
            printf("FAIL line %d: %s\n", __LINE__, #c);                                                    \
        }                                                                                                  \
    } while (0)

static volatile int live;
struct Guard {
    int *counter;
    explicit Guard(int *c) : counter(c) { live = live + 1; }
    ~Guard() { (*counter)++; live = live - 1; }
};

struct Base {
    virtual ~Base() {}
    virtual const char *name() const { return "Base"; }
};
struct Derived : Base {
    int v;
    explicit Derived(int x) : v(x) {}
    const char *name() const override { return "Derived"; }
};

#define NOINLINE __attribute__((noinline))

static NOINLINE void thrower(int v) { throw v; }

static NOINLINE void level3(int *dt, int v)
{
    Guard g(dt);
    thrower(v);
}
static NOINLINE void level2(int *dt, int v)
{
    Guard g1(dt);
    std::string s = "level2 owns heap memory, freed during unwinding";
    level3(dt, v + (int)s.size() - (int)s.size());
}
static NOINLINE void level1(int *dt, int v)
{
    Guard g1(dt);
    Guard g2(dt);
    level2(dt, v);
}

static NOINLINE void throw_derived(int v) { throw Derived(v); }
static NOINLINE void throw_rt(const char *m) { throw std::runtime_error(m); }

static NOINLINE void rethrower(int *dt)
{
    Guard g(dt);
    try {
        thrower(7);
    } catch (int) {
        throw; // rethrow
    }
}

static NOINLINE void nested(int *log)
{
    try {
        thrower(1);
    } catch (int a) {
        *log += a;
        try {
            throw_rt("inner");
        } catch (const std::runtime_error &e) {
            *log += 10 * (int)strlen(e.what());
        }
        try {
            thrower(2);
        } catch (int b) {
            *log += 1000 * b;
        }
    }
}

typedef void (*fnptr)(int);
static NOINLINE void call_through(fnptr f, int v) { f(v); }

static NOINLINE void via_function(const std::function<void(int)> &f, int v) { f(v); }

// callee-saved registers: values live across the call must survive a caught exception
static NOINLINE void clobber_and_throw(int v)
{
    asm volatile("" ::: "rbx", "rsi", "rdi", "r12", "r13", "r14", "r15", "xmm6", "xmm7", "xmm8", "xmm9",
                 "xmm10", "xmm11", "xmm12", "xmm13", "xmm14", "xmm15");
    int dt = 0;
    Guard g(&dt); // a cleanup landing pad in the frame that saved them
    thrower(v);
}

static NOINLINE int deep(int *dt, int n)
{
    Guard g(dt);
    if (n == 0)
        thrower(77);
    return deep(dt, n - 1) + 1;
}

static volatile uint64_t seed = 0x1234567;
static volatile double dseed = 1.5;
static NOINLINE int regs_survive()
{
    uint64_t a = seed + 1, b = seed + 2, c = seed + 3, d = seed + 4, e = seed + 5, f = seed + 6, g = seed + 7;
    double x0 = dseed + 1, x1 = dseed + 2, x2 = dseed + 3, x3 = dseed + 4, x4 = dseed + 5, x5 = dseed + 6,
           x6 = dseed + 7, x7 = dseed + 8, x8 = dseed + 9, x9 = dseed + 10;
    int caught = 0;
    try {
        clobber_and_throw(5);
    } catch (int) {
        caught = 1;
    }
    int ok = caught && a == seed + 1 && b == seed + 2 && c == seed + 3 && d == seed + 4 && e == seed + 5 &&
             f == seed + 6 && g == seed + 7 && x0 == dseed + 1 && x1 == dseed + 2 && x2 == dseed + 3 &&
             x3 == dseed + 4 && x4 == dseed + 5 && x5 == dseed + 6 && x6 == dseed + 7 && x7 == dseed + 8 &&
             x8 == dseed + 9 && x9 == dseed + 10;
    return ok;
}

static DWORD WINAPI thread_main(void *arg)
{
    int *out = (int *)arg;
    int dt = 0;
    for (int i = 0; i < 200; i++) {
        try {
            level1(&dt, i);
        } catch (int v) {
            if (v == i)
                (*out)++;
        }
    }
    try {
        throw_rt("from thread");
    } catch (const std::exception &e) {
        if (!strcmp(e.what(), "from thread"))
            (*out) += 1000;
    }
    return dt == 200 * 4 ? 0 : 1;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IONBF, 0);
    if (argc > 1 && !strcmp(argv[1], "uncaught")) {
        printf("about to throw\n");
        throw std::runtime_error("nobody catches this");
    }

    // 1. same function
    {
        int got = 0;
        try {
            throw 42;
        } catch (int v) {
            got = v;
        }
        CHECK(got == 42);
    }
    // 2. several frames, destructors run during unwinding (cleanup landing pads + _Unwind_Resume)
    {
        int dt = 0, got = 0;
        try {
            level1(&dt, 9);
        } catch (int v) {
            got = v;
        }
        CHECK(got == 9);
        CHECK(dt == 4); // g1,g2 in level1, g1 in level2, g in level3
        CHECK(live == 0);
    }
    // 3. catch by base class (and by value type that does not match first)
    {
        int got = 0;
        const char *nm = "";
        try {
            try {
                throw_derived(5);
            } catch (const std::string &) {
                got = -1;
            } catch (const Base &b) {
                got = 1;
                nm = b.name();
            }
        } catch (...) {
            got = -2;
        }
        CHECK(got == 1);
        CHECK(!strcmp(nm, "Derived"));
    }
    // 4. rethrow
    {
        int dt = 0, got = 0;
        try {
            rethrower(&dt);
        } catch (int v) {
            got = v;
        }
        CHECK(got == 7);
        CHECK(dt == 1);
    }
    // 5. nested try in catch
    {
        int log = 0;
        nested(&log);
        CHECK(log == 1 + 50 + 2000);
    }
    // 6. through a function pointer and std::function
    {
        int got = 0;
        try {
            call_through(thrower, 11);
        } catch (int v) {
            got = v;
        }
        CHECK(got == 11);
        got = 0;
        int cap = 3;
        try {
            via_function([&](int v) { Guard g(&cap); thrower(v + 1); }, 20);
        } catch (int v) {
            got = v;
        }
        CHECK(got == 21 && cap == 4);
    }
    // 7. catch(...)
    {
        int got = 0;
        try {
            throw_rt("x");
        } catch (...) {
            got = 1;
        }
        CHECK(got == 1);
        try {
            throw 1.5;
        } catch (...) {
            got = 2;
        }
        CHECK(got == 2);
    }
    // 8. std::runtime_error what(), std::exception base
    {
        std::string w;
        try {
            throw_rt("runtime failure 123");
        } catch (const std::exception &e) {
            w = e.what();
        }
        CHECK(w == "runtime failure 123");
        w.clear();
        try {
            std::string s("abc");
            (void)s.at(10);
        } catch (const std::out_of_range &e) {
            w = "oor";
        }
        CHECK(w == "oor");
        try {
            std::function<void()> f;
            f();
        } catch (const std::bad_function_call &) {
            w = "bfc";
        }
        CHECK(w == "bfc");
    }
    // 9. second thread
    {
        int out = 0;
        HANDLE h = CreateThread(NULL, 0, thread_main, &out, 0, NULL);
        WaitForSingleObject(h, INFINITE);
        DWORD code = 99;
        GetExitCodeThread(h, &code);
        CHECK(code == 0);
        CHECK(out == 200 + 1000);
    }
    // 10. many iterations
    {
        int dt = 0, ok = 0;
        for (int i = 0; i < 50000; i++) {
            try {
                level1(&dt, i);
            } catch (int v) {
                ok += v == i;
            }
        }
        CHECK(ok == 50000);
        CHECK(dt == 50000 * 4);
        CHECK(live == 0);
    }
    // 10b. deep recursion: every frame has a cleanup
    {
        int dt = 0, got = 0;
        try {
            deep(&dt, 5000);
        } catch (int v) {
            got = v;
        }
        CHECK(got == 77 && dt == 5001);
    }
    // 10c. four threads unwinding at the same time
    {
        int out[4] = {0, 0, 0, 0};
        HANDLE h[4];
        for (int i = 0; i < 4; i++)
            h[i] = CreateThread(NULL, 0, thread_main, &out[i], 0, NULL);
        WaitForMultipleObjects(4, h, TRUE, INFINITE);
        for (int i = 0; i < 4; i++) {
            DWORD code = 99;
            GetExitCodeThread(h[i], &code);
            CHECK(code == 0 && out[i] == 1200);
        }
    }
    // 11. callee-saved registers preserved across a caught exception
    for (int i = 0; i < 100; i++)
        CHECK(regs_survive());
    printf("checks=%d fails=%d\n", checks, fails);
    return fails != 0;
}
