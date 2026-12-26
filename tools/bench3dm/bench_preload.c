/* Loaded into the solver process by bench.py (LD_PRELOAD, Linux only).

   BENCH_CPU_CLOCK=1        the monotonic clock answers with the processor time of the process, so every time limit of an
                            engine becomes a limit of processor time and does not depend on how busy the computer is.
   BENCH_NFP_OPTIONS=3=1    sets fields of NfpOptions by position (0 = structSize), for switches the nesting job does
                            not offer; BENCH_NFP_LIB names the library that is being measured. */
#define _GNU_SOURCE
#include <dlfcn.h>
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
