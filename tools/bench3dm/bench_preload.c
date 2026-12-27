/* Loaded into the solver process by bench.py (LD_PRELOAD, Linux only).

   BENCH_CPU_CLOCK=1        the monotonic clock answers with the processor time of the process, so every time limit of an
                            engine becomes a limit of processor time and does not depend on how busy the computer is.
   BENCH_NFP_OPTIONS=3=1    sets fields of NfpOptions by position (0 = structSize), for switches the nesting job does
                            not offer; BENCH_NFP_LIB names the library that is being measured. */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>

static int cpu_clock;
__attribute__((constructor)) static void read_settings(void) {
    const char* e = getenv("BENCH_CPU_CLOCK");
    cpu_clock = e && *e == '1';
}

int clock_gettime(clockid_t id, struct timespec* out) {
    if (cpu_clock && id == CLOCK_MONOTONIC) id = CLOCK_PROCESS_CPUTIME_ID;
    return (int)syscall(SYS_clock_gettime, id, out);
}

/* A wait with a deadline on that clock: the deadline goes back to the real clock, or the wait would end at once and a thread
   that looks every few milliseconds would take processor time all along. */
int pthread_cond_clockwait(pthread_cond_t* c, pthread_mutex_t* m, clockid_t id, const struct timespec* until) {
    static int (*real)(pthread_cond_t*, pthread_mutex_t*, clockid_t, const struct timespec*);
    struct timespec t = *until, shown, now;
    if (!real) real = (int (*)(pthread_cond_t*, pthread_mutex_t*, clockid_t, const struct timespec*))dlsym(RTLD_NEXT, "pthread_cond_clockwait");
    if (cpu_clock && id == CLOCK_MONOTONIC) {
        clock_gettime(id, &shown);
        syscall(SYS_clock_gettime, id, &now);
        const long long ns = (until->tv_sec - shown.tv_sec + now.tv_sec) * 1000000000LL + until->tv_nsec - shown.tv_nsec + now.tv_nsec;
        t.tv_sec = ns / 1000000000LL;
        t.tv_nsec = ns % 1000000000LL;
    }
    return real(c, m, id, &t);
}

typedef const void* P;
typedef int (*Nest)(int, P, P, P, P, P, P, P, int, P, P, P, P, P, P, P, P, P, P, P, P, P, P);
int nfp_nest_ex(int parts, P a, P b, P c, P d, P e, P f, P g, int sheets, P h, P i, P j, P k, P l, P params, P options,
                P tx, P ty, P angle, P sheet, P index, P used, P fitness) {
    static Nest real;
    int copy[64] = {0};
    if (!real) real = (Nest)dlsym(dlopen(getenv("BENCH_NFP_LIB"), RTLD_NOW), "nfp_nest_ex");
    const char* text = getenv("BENCH_NFP_OPTIONS");
    if (text && options) {
        int field, value, size = *(const int*)options;
        if (size > (int)sizeof copy) size = sizeof copy;
        memcpy(copy, options, size);
        for (; text && sscanf(text, "%d=%d", &field, &value) == 2; text = strchr(text, ','), text = text ? text + 1 : 0)
            if (field > 0 && field < 64) copy[field] = value;
        options = copy;
    }
    return real(parts, a, b, c, d, e, f, g, sheets, h, i, j, k, l, params, options, tx, ty, angle, sheet, index, used, fitness);
}
