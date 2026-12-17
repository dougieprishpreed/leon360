/* leon360: the Linux CPU sets of <sched.h> on the Xbox 360 (xSDK), for CubeEvil4's re4_cpu_info.h, which steers its
 * threads between a phone's big and little cores. The Xenon's six hardware threads are all alike and the xSDK places
 * threads itself, so setting an affinity fails (the code then leaves the thread where it is) and asking for one
 * gives all six threads. There is no /sys/devices/system/cpu: the core layout is read as unknown. */
#ifndef LEON360_XSDK_SCHED_H
#define LEON360_XSDK_SCHED_H

#include_next <sched.h>

#include <stddef.h>
#include <errno.h>

#ifndef CPU_SETSIZE
#define CPU_SETSIZE 32
typedef struct {
    unsigned long bits;
} cpu_set_t;

#define CPU_ZERO(s) ((s)->bits = 0)
#define CPU_SET(c, s) ((s)->bits |= 1ul << (c))
#define CPU_CLR(c, s) ((s)->bits &= ~(1ul << (c)))
#define CPU_ISSET(c, s) ((int) (((s)->bits >> (c)) & 1ul))
#define CPU_COUNT(s) __builtin_popcountl((s)->bits)
#define CPU_EQUAL(a, b) ((a)->bits == (b)->bits)
#define CPU_AND(d, a, b) ((d)->bits = (a)->bits & (b)->bits)
#define CPU_OR(d, a, b) ((d)->bits = (a)->bits | (b)->bits)

#define LEON360_XENON_THREADS 6

static inline int sched_setaffinity(int pid, size_t size, const cpu_set_t* set)
{
    (void) pid;
    (void) size;
    (void) set;
    errno = ENOSYS;
    return -1;
}

static inline int sched_getaffinity(int pid, size_t size, cpu_set_t* set)
{
    (void) pid;
    (void) size;
    set->bits = (1ul << LEON360_XENON_THREADS) - 1;
    return 0;
}

/* newlib declares sched_getcpu; core/runtime/l360_xsdk_compat.c defines it */
#endif

#endif
