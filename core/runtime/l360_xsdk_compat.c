/* leon360: what CubeEvil4's runtime calls that the xSDK's newlib declares but does not define. */
#ifdef LEON360_XSDK
#include <sched.h>

/* re4_cpu_info.h asks which core a thread is on, for its log: the xSDK does not say */
int sched_getcpu(void)
{
    return 0;
}
#endif
