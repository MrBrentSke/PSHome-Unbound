/* MinGW's msvcrt headers have no timespec_get(). */
#pragma once
#if defined(__MINGW32__) && !defined(TIME_UTC)
#include <time.h>
#define TIME_UTC 1
static inline int timespec_get(struct timespec* ts, int base) { return clock_gettime(CLOCK_REALTIME, ts) == 0 ? base : 0; }
#endif
