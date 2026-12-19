/* Minimal <sys/time.h> for building QuickJS with the Microsoft compiler headers, which lack it.
   QuickJS uses only struct timeval and gettimeofday (js_random_init, date_now). */
#ifndef BMOE_QUICKJS_SYS_TIME_H
#define BMOE_QUICKJS_SYS_TIME_H

#include <time.h>
#include <windows.h>

struct timeval {
    long tv_sec;
    long tv_usec;
};

static __inline int gettimeofday(struct timeval * tv, void * tz) {
    FILETIME ft;
    unsigned long long t;
    (void) tz;
    GetSystemTimeAsFileTime(&ft);
    t = ((unsigned long long) ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    t -= 116444736000000000ULL; /* 1601-01-01 to 1970-01-01, in 100 ns */
    tv->tv_sec = (long) (t / 10000000ULL);
    tv->tv_usec = (long) ((t % 10000000ULL) / 10);
    return 0;
}

#endif
