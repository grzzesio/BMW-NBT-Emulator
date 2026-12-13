#include "glh.h"
#include <sched.h>
#include <time.h>
#include <unistd.h>

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

void glh_idle_init(glh_idle *w) { w->last_activity_ns = now_ns(); }
void glh_idle_touch(glh_idle *w) { w->last_activity_ns = now_ns(); }
void glh_idle_wait(glh_idle *w)
{
    if (now_ns() - w->last_activity_ns < 3000000ull) {
        sched_yield();
        return;
    }
    usleep(1000);
}
void glh_idle_close(glh_idle *w) { (void)w; }
