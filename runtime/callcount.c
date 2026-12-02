/* Call counts of runtime functions, for profiling (relinker option --count-calls).
 *
 * With --count-calls every import bound to a runtime function goes through a thunk that
 * increments __aw_callcount_ctr[i] (one 64-byte line per function) before jumping to it.
 * This file writes the counts to $ANYWIN_CALLS_OUT (default /tmp/anywin-calls.<pid>.txt):
 * every 5 seconds from a helper thread (so a crash or kill still leaves data) and at exit.
 * Programs relinked without the option have no counters (weak symbols are null). */
#include "aw.h"
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>

extern const uint64_t __aw_callcount_n __attribute__((weak));
extern const char *const __aw_callcount_names[] __attribute__((weak));
extern volatile uint64_t __aw_callcount_ctr[] __attribute__((weak));

static char cc_path[512];
static struct timespec cc_t0;
static pthread_mutex_t cc_lock = PTHREAD_MUTEX_INITIALIZER;

static int cc_cmp(const void *a, const void *b)
{
    uint64_t x = ((const uint64_t *)a)[0], y = ((const uint64_t *)b)[0];
    return x < y ? 1 : x > y ? -1 : 0;
}

void aw_callcount_dump(void)
{
    if (!&__aw_callcount_n || !cc_path[0])
        return;
    pthread_mutex_lock(&cc_lock);
    uint64_t n = __aw_callcount_n, total = 0;
    uint64_t(*rows)[2] = malloc(n * sizeof *rows);
    if (!rows) {
        pthread_mutex_unlock(&cc_lock);
        return;
    }
    for (uint64_t i = 0; i < n; i++) {
        rows[i][0] = __aw_callcount_ctr[i * 8];
        rows[i][1] = i;
        total += rows[i][0];
    }
    qsort(rows, n, sizeof *rows, cc_cmp);
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    double secs = (t.tv_sec - cc_t0.tv_sec) + (t.tv_nsec - cc_t0.tv_nsec) / 1e9;
    if (secs <= 0)
        secs = 1e-9;
    char tmp[600];
    snprintf(tmp, sizeof tmp, "%s.tmp", cc_path);
    FILE *f = fopen(tmp, "w");
    if (f) {
        fprintf(f, "# anywin call counts: %.1f s, %llu calls (%.0f/s), %llu functions\n", secs,
                (unsigned long long)total, total / secs, (unsigned long long)n);
        fprintf(f, "# %14s %12s  %s\n", "calls", "calls/s", "function");
        for (uint64_t i = 0; i < n && rows[i][0]; i++)
            fprintf(f, "%16llu %12.0f  %s\n", (unsigned long long)rows[i][0], rows[i][0] / secs,
                    __aw_callcount_names[rows[i][1]]);
        fclose(f);
        rename(tmp, cc_path);
    }
    free(rows);
    pthread_mutex_unlock(&cc_lock);
}

static void *cc_thread(void *arg)
{
    (void)arg;
    for (;;) {
        sleep(5);
        aw_callcount_dump();
    }
    return NULL;
}

__attribute__((constructor)) static void cc_init(void)
{
    if (!&__aw_callcount_n)
        return;
    clock_gettime(CLOCK_MONOTONIC, &cc_t0);
    const char *p = getenv("ANYWIN_CALLS_OUT");
    if (p && *p)
        snprintf(cc_path, sizeof cc_path, "%s", p);
    else
        snprintf(cc_path, sizeof cc_path, "/tmp/anywin-calls.%d.txt", (int)getpid());
    atexit(aw_callcount_dump);
    pthread_t th;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_create(&th, &a, cc_thread, NULL);
    pthread_attr_destroy(&a);
}
