/* Two-core QNX 8 scheduling experiment. Callers on CPU 1, all other threads on CPU 0. */
#include <errno.h>
#include <inttypes.h>
#include <pthread.h>
#include <sched.h>
#include <semaphore.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/neutrino.h>
#include <time.h>

enum { BASE = 10, PROBE = 30, N = 25 };
enum mode { BEFORE, AFTER, WORKER, FIXED, RESET, BURST, OFFLOAD, QUIET };
static const char *names[] = { "before", "after", "worker", "fixed", "reset", "burst", "offload", "quiet" };
static int chid, coid;
static enum mode mode;
static sem_t ready, release_probe, probe_done, work, work_done;
static uint64_t observed, finished;
static unsigned digest;
static int during, after;
static sem_t start_second, second_done, retire;
static uint64_t second_wait;
static int use_worker(void) { return mode == WORKER || mode == OFFLOAD; }
static int use_second(void) { return mode == BURST || mode == OFFLOAD || mode == QUIET; }
static int reset(void) { return mode == RESET || mode == BURST || mode == QUIET; }

static void check(int result, const char *where)
{
    if (result == -1) {
        perror(where);
        exit(EXIT_FAILURE);
    }
}
#define CHECK(expr) check((expr), #expr)
static void posix(int result)
{
    if (result) { errno = result; check(-1, "pthread"); }
}
static void wait_sem(sem_t *s)
{
    while (sem_wait(s) == -1)
        if (errno != EINTR) check(-1, "sem_wait");
}
static uint64_t now(void)
{
    struct timespec t;
    CHECK(clock_gettime(CLOCK_MONOTONIC, &t));
    return (uint64_t)t.tv_sec * 1000000000 + t.tv_nsec;
}
static int effective(int tid)
{
    struct sched_param p;
    int policy = SchedGet(0, tid, &p);
    CHECK(policy);
    if (policy != SCHED_FIFO) { fputs("Expected SCHED_FIFO\n",stderr); exit(2); }
    return p.sched_curpriority;
}
static void run_on(unsigned cpu, int priority)
{
    CHECK(ThreadCtl(_NTO_TCTL_RUNMASK, (void *)((uintptr_t)1 << cpu)));
    struct sched_param p = { .sched_priority = priority };
    posix(pthread_setschedparam(pthread_self(), SCHED_FIFO, &p));
    if (effective(0) != priority) { fputs("Priority mismatch\n",stderr); exit(2); }
}

/* Same bounded computation in every case. Consume the result outside the server. */
static void compute(unsigned value)
{
    for (unsigned i=0; i<3000000; ++i) {
        value ^= value << 13;
        value ^= value >> 17;
        value ^= value << 5;
    }
    digest = value;
    finished = now();
}
static unsigned pending;
static void *worker(void *unused)
{
    (void)unused;
    run_on(0, BASE);
    CHECK(sem_post(&ready));
    for (unsigned i=0; i<N; ++i) {
        wait_sem(&work);
        compute(pending);
        CHECK(sem_post(&work_done));
    }
    wait_sem(&retire);
    return NULL;
}
/* On CPU 1 this client preempts the first caller until its MsgSend blocks. */
static void *second(void *unused)
{
    (void)unused;
    run_on(1, mode == QUIET ? 29 : 32);
    CHECK(sem_post(&ready));
    for (unsigned i=0; i<N; ++i) {
        wait_sem(&start_second);
        unsigned ping = 0, pong = 0;
        uint64_t start = now();
        CHECK(MsgSend(coid, &ping, sizeof ping, &pong, sizeof pong));
        second_wait = now()-start;
        if (pong != 1) exit(2);
        CHECK(sem_post(&second_done));
    }
    return NULL;
}
static void *probe(void *unused)
{
    (void)unused;
    run_on(0, PROBE);
    CHECK(sem_post(&ready));
    for (unsigned i=0; i<N; ++i) {
        wait_sem(&release_probe);
        observed = now();
        CHECK(sem_post(&probe_done));
    }
    return NULL;
}
static void *server(void *unused)
{
    (void)unused;
    run_on(0, BASE);
    CHECK(sem_post(&ready));
    for (unsigned i=0; i<N; ++i) {
        unsigned request;
        rcvid_t id = MsgReceive(chid, &request, sizeof request, NULL);
        if (id <= 0) { perror("MsgReceive"); exit(2); }
        during = effective(0);
        if (mode == BEFORE) compute(request);
        unsigned reply = request + 1;
        CHECK(MsgReply(id, 0, &reply, sizeof reply));
        if (reset()) posix(pthread_setschedprio(pthread_self(), BASE));
        after = effective(0);
        if (reset() || use_second()) CHECK(sem_post(&ready));
        if (use_worker()) {
            pending = request;
            CHECK(sem_post(&work));
        } else {
            if (mode != BEFORE) compute(request);
            CHECK(sem_post(&work_done));
        }
        if (use_second()) {
            id = MsgReceive(chid, &request, sizeof request, NULL);
            if (id <= 0 || request != 0) exit(2);
            reply = 1;
            CHECK(MsgReply(id, 0, &reply, sizeof reply));
        }
    }
    wait_sem(&retire);
    return NULL;
}
static void test(enum mode which, int priority)
{
    mode = which;
    run_on(1, priority);
    chid = ChannelCreate(_NTO_CHF_PRIVATE | (mode == FIXED ? _NTO_CHF_FIXED_PRIORITY : 0));
    CHECK(chid);
    coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);
    CHECK(coid);
    pthread_t s, p, w = 0, b = 0;
    posix(pthread_create(&p, NULL, probe, NULL));
    posix(pthread_create(&s, NULL, server, NULL));
    if (use_second()) posix(pthread_create(&b, NULL, second, NULL));
    if (use_worker()) posix(pthread_create(&w, NULL, worker, NULL));
    for (int i=0; i<(2 + use_worker() + use_second()); ++i) wait_sem(&ready);

    for (unsigned seq=1; seq<=N; ++seq) {
        if (use_second()) posix(pthread_setschedprio(pthread_self(), priority));
        unsigned response = 0;
        uint64_t start = now();
        CHECK(MsgSend(coid, &seq, sizeof seq, &response, sizeof response));
        uint64_t returned = now();
        if (reset() || use_second()) wait_sem(&ready);
        if (use_second()) {
            /* Let either second caller run first, at 29 or 32, on the client core. */
            posix(pthread_setschedprio(pthread_self(), 25));
            CHECK(sem_post(&start_second));
        }
        /* Sample the thread doing the background work from the other CPU. */
        int sampled = effective(use_worker() ? w : s);
        uint64_t released = now();
        CHECK(sem_post(&release_probe));
        wait_sem(&probe_done);
        wait_sem(&work_done);
        if (use_second()) wait_sem(&second_done);
        if (response != seq+1 || observed < released || returned < start || finished < start) {
            fputs("Inconsistent reply or timestamps\n",stderr);
            exit(2);
        }
        printf("%s,%d,%u,%d,%d,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%u,%d,%" PRIu64 ",%" PRIu64 "\n",
               names[mode], priority, seq, during, after, returned-start,
               observed-released, finished-start, digest, sampled,
               released-returned, use_second() ? second_wait : (uint64_t)0);
    }
    CHECK(sem_post(&retire));
    if (use_worker()) CHECK(sem_post(&retire));
    if (use_second()) posix(pthread_join(b, NULL));
    posix(pthread_join(s, NULL));
    posix(pthread_join(p, NULL));
    if (use_worker()) posix(pthread_join(w, NULL));
    CHECK(ConnectDetach(coid));
    CHECK(ChannelDestroy(chid));
}
int main(int argc, char **argv)
{
    sem_t *sems[] = { &ready, &release_probe, &probe_done, &work, &work_done,
                      &start_second, &second_done, &retire };
    for (size_t i=0; i<sizeof sems/sizeof *sems; ++i) CHECK(sem_init(sems[i],0,0));
    puts("mode,caller,seq,received_priority,after_priority,reply_ns,probe_ns,work_end_ns,digest,sampled_priority,release_gap_ns,second_ns");
    static const struct { enum mode which; int priority; } cases[] = {
        { BEFORE,31 }, { AFTER,28 }, { AFTER,29 }, { AFTER,30 },
        { AFTER,31 }, { AFTER,32 }, { WORKER,31 }, { FIXED,31 },
        { RESET,31 }, { QUIET,31 }, { BURST,31 }, { OFFLOAD,31 }
    };
    size_t count = sizeof cases/sizeof *cases;
    for (size_t i=0; i<count; ++i) {
        size_t j = argc == 2 && !strcmp(argv[1],"reverse") ? count-1-i : i;
        test(cases[j].which, cases[j].priority);
    }
    for (size_t i=0; i<sizeof sems/sizeof *sems; ++i) CHECK(sem_destroy(sems[i]));
    puts("PROBE COMPLETE");
    return 0;
}
