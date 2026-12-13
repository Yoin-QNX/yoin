#ifndef YOIN_COMMON_H
#define YOIN_COMMON_H
#include <errno.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/dispatch.h>
#include <sys/neutrino.h>
#include <time.h>

static inline void fail(const char *what)
{
    perror(what);
    exit(2);
}
#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if ((expr) == -1)                                                                          \
            fail(#expr);                                                                           \
    } while (0)
#define THREAD(expr)                                                                               \
    do {                                                                                           \
        int err_ = (expr);                                                                         \
        if (err_) {                                                                                \
            errno = err_;                                                                          \
            fail(#expr);                                                                           \
        }                                                                                          \
    } while (0)

static inline void wait_for(sem_t *s)
{
    while (sem_wait(s) == -1)
        if (errno != EINTR)
            fail("sem_wait");
}

/* Pin the calling thread to one CPU (QNX run mask) and make it FIFO at `priority`. */
static inline void schedule_on(int cpu, int priority)
{
    CHECK(ThreadCtl(_NTO_TCTL_RUNMASK, (void *)((uintptr_t)1 << cpu)));
    struct sched_param p = {.sched_priority = priority};
    THREAD(pthread_setschedparam(pthread_self(), SCHED_FIFO, &p));
    int policy = SchedGet(0, 0, &p);
    if (policy != SCHED_FIFO || p.sched_curpriority != priority) {
        fprintf(stderr, "Could not establish FIFO priority %d on CPU %d\n", priority, cpu);
        exit(2);
    }
}
#endif
