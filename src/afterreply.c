#include "common.h"
#include "protocol.h"
#include <inttypes.h>
#include <stdbool.h>
#include <signal.h>
#include <unistd.h>

enum { MAX_BYTES = 1024, MAX_TRIALS = 1000 };
struct message {
    unsigned char bytes[MAX_BYTES];
    size_t len;
};
struct config {
    const char *name, *json;
    int low, high, probe, first, trials, cpu, client_cpu, budget, delay, settle, tid;
    bool demo;
    struct message request, second;
};
struct sample {
    uint64_t reply, wait, followup, gap, collected;
    int before, after;
    uint32_t crc;
};
static struct config cfg = {.low = 28,
                            .high = 32,
                            .probe = 30,
                            .first = 31,
                            .trials = 10,
                            .budget = 1000,
                            .client_cpu = 1,
                            .delay = 200,
                            .settle = 10};
static int coid, priority;
static pid_t server_pid;
static sem_t ready, start_probe, probe_done, start_next, next_done;
static uint64_t woke, next_time;

static uint64_t now(void)
{
    struct timespec ts;
    CHECK(clock_gettime(CLOCK_MONOTONIC, &ts));
    return (uint64_t)ts.tv_sec * 1000000000u + ts.tv_nsec;
}

/* Table-driven calculation independent of the service's bitwise implementation. */
static uint32_t reference(const struct job *job)
{
    uint32_t table[256];
    for (unsigned i = 0; i < 256; ++i) {
        uint32_t x = i;
        for (int b = 0; b < 8; ++b)
            x = (x & 1) ? (x >> 1) ^ 0xedb88320u : x >> 1;
        table[i] = x;
    }
    uint32_t c = UINT32_MAX;
    for (int n = 0; n < COPIES; ++n)
        for (int i = 0; i < BLOCK; ++i)
            c = table[(c ^ job->bytes[i]) & 255] ^ (c >> 8);
    return ~c;
}
static void invalid(const char *message)
{
    fprintf(stderr, "afterreply: %s\n", message);
    exit(2);
}
static uint64_t send_request(const struct message *m, uint16_t expected)
{
    unsigned char reply[MAX_BYTES] = {0};
    uint64_t start = now();
    long status = MsgSend(coid, m->bytes, m->len, reply, sizeof reply);
    uint64_t elapsed = now() - start;
    if (status == -1)
        fail("MsgSend");
    if (status || (cfg.demo && memcmp(reply, &expected, sizeof expected)))
        invalid("unexpected reply");
    return elapsed;
}
static void *next_caller(void *arg)
{
    (void)arg;
    schedule_on(cfg.client_cpu, priority);
    CHECK(sem_post(&ready));
    for (int i = 0; i < cfg.trials; ++i) {
        wait_for(&start_next);
        next_time = send_request(&cfg.second, PING);
        CHECK(sem_post(&next_done));
    }
    return NULL;
}
static void *observer(void *arg)
{
    (void)arg;
    schedule_on(cfg.cpu, cfg.probe);
    CHECK(sem_post(&ready));
    for (int i = 0; i < cfg.trials; ++i) {
        wait_for(&start_probe);
        woke = now();
        CHECK(sem_post(&probe_done));
    }
    return NULL;
}
/* Optional external snapshots. Timing verdicts never depend on these. */
static int snapshot(void)
{
    if (!cfg.tid)
        return 0;
    struct sched_param param;
    CHECK(SchedGet(server_pid, cfg.tid, &param));
    return param.sched_curpriority;
}

static void measure(struct sample *samples)
{
    pthread_t observer_id, next_id = 0;
    THREAD(pthread_create(&observer_id, NULL, observer, NULL));
    if (priority)
        THREAD(pthread_create(&next_id, NULL, next_caller, NULL));
    wait_for(&ready);
    if (priority)
        wait_for(&ready);

    for (int i = 0; i < cfg.trials; ++i) {
        struct sample *s = &samples[i];
        alarm(30);
        struct job job = {.type = JOB};
        if (cfg.demo) {
            for (int j = 0; j < BLOCK; ++j)
                job.bytes[j] = (unsigned char)(17 * i + j + (i >> 8) * (j + 1));
            memcpy(cfg.request.bytes, &job, sizeof job);
            cfg.request.len = sizeof job;
        }
        THREAD(pthread_setschedprio(pthread_self(), cfg.first));
        uint64_t start = now();
        s->reply = send_request(&cfg.request, JOB);
        uint64_t returned = now();
        /* Give the service time to enter post-reply work. No server handshake. */
        while (now() - returned < (uint64_t)cfg.delay * 1000) {
        }
        s->before = snapshot();
        if (priority) {
            /* Both callers use one CPU. The second preempts us until it blocks. */
            THREAD(pthread_setschedprio(pthread_self(), 1));
            CHECK(sem_post(&start_next));
        }
        s->after = snapshot();
        uint64_t released = now();
        CHECK(sem_post(&start_probe));
        wait_for(&probe_done);
        if (priority)
            wait_for(&next_done);
        if (woke < released)
            invalid("non-monotonic clock");
        s->wait = woke - released;
        s->gap = released - returned;
        s->followup = priority ? next_time : 0;
        if (cfg.demo) {
            uint16_t cmd = RESULT;
            long status = MsgSend(coid, &cmd, sizeof cmd, &s->crc, sizeof s->crc);
            s->collected = now() - start;
            if (status < 0)
                fail("collect CRC");
            if (status || s->crc != reference(&job))
                invalid("CRC mismatch");
        } else if (cfg.settle) {
            struct timespec t = {.tv_sec = cfg.settle / 1000,
                                 .tv_nsec = (cfg.settle % 1000) * 1000000L};
            CHECK(nanosleep(&t, NULL));
        }
    }
    THREAD(pthread_join(observer_id, NULL));
    if (priority)
        THREAD(pthread_join(next_id, NULL));
}
static int compare(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}
static double median(uint64_t *values)
{
    qsort(values, cfg.trials, sizeof *values, compare);
    return (values[(cfg.trials - 1) / 2] + values[cfg.trials / 2]) / 2000.0;
}
static struct sample samples[MAX_TRIALS];
static int row(FILE *out)
{
    uint64_t reply[MAX_TRIALS], wait[MAX_TRIALS], followup[MAX_TRIALS];
    int late = 0;
    measure(samples);
    for (int i = 0; i < cfg.trials; ++i) {
        struct sample *s = &samples[i];
        reply[i] = s->reply;
        wait[i] = s->wait;
        followup[i] = s->followup;
        if (wait[i] > (uint64_t)cfg.budget * 1000)
            ++late;
        if (out)
            fprintf(out,
                    "%s[%d,%d,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%u,%d,%d,%" PRIu64
                    "]",
                    priority || i ? ",\n" : "", priority, i, s->reply, s->wait, s->followup, s->gap,
                    s->crc, s->before, s->after, s->collected);
    }
    char label[16], second[24], levels[24] = "-";
    if (cfg.tid) {
        snprintf(levels, sizeof levels, "%d>%d", samples[0].before, samples[0].after);
        for (int i = 1; i < cfg.trials; ++i)
            if (samples[i].before != samples[0].before || samples[i].after != samples[0].after)
                strcpy(levels, "mixed");
    }
    snprintf(label, sizeof label, "%d", priority);
    snprintf(second, sizeof second, "%.1f", median(followup));
    double reply_us = median(reply), wait_us = median(wait);
    printf("%6s %10.1f %10s %10.1f %9s %5d/%-4d  %s\n", priority ? label : "none", reply_us,
           priority ? second : "-", wait_us, levels, late, cfg.trials, late ? "LATE" : "OK");
    fflush(stdout);
    return late;
}
static void usage(void)
{
    puts("afterreply NAME (--demo | --request HEX [--second HEX]) [options]\n"
         "  --budget US     maximum probe wait per trial (1000)\n"
         "  --probe P       FIFO probe priority (30)\n"
         "  --first P       first request priority (31)\n"
         "  --range LO:HI   second priorities, inclusive (28:32, allowed 2..63)\n"
         "  --trials N      repetitions per row (10)\n"
         "  --delay US      delay after reply before next caller or probe (200)\n"
         "  --cpu N         probe CPU (0), should match the server CPU\n"
         "  --caller-cpu N  client CPU (1), distinct from probe CPU\n"
         "  --settle MS     spacing after each raw trial (10)\n"
         "  --tid ID        sample priority of this service thread (optional)\n"
         "  --json PATH     write measurements and verdict to a file\n"
         "Raw requests are 1..1024 bytes in wire order and must return status 0.\n"
         "Exit 0 within budget, 1 any late probe, 2 error.");
}

static int number(const char *s, int low, int high)
{
    if (!*s || strspn(s, "0123456789") != strlen(s))
        invalid("expected decimal digits");
    long n = strtol(s, NULL, 10);
    if (n < low || n > high)
        invalid("number outside allowed range");
    return (int)n;
}
static void decode(struct message *msg, const char *hex)
{
    size_t n = strlen(hex);
    if (!n || n % 2 || n > 2 * MAX_BYTES || strspn(hex, "0123456789abcdefABCDEF") != n)
        invalid("expected 1..1024 bytes as pairs of hex digits");
    msg->len = n / 2;
    for (size_t i = 0; i < msg->len; ++i) {
        char pair[] = {hex[i * 2], hex[i * 2 + 1], 0};
        msg->bytes[i] = (unsigned char)strtol(pair, NULL, 16);
    }
}
static void parse(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--help")) {
        usage();
        exit(0);
    }
    if (argc < 3) {
        usage();
        exit(2);
    }
    cfg.name = argv[1];
    if (!*cfg.name || strlen(cfg.name) > 120 || cfg.name[0] == '/' || strstr(cfg.name, "..") ||
        strspn(cfg.name, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./-") !=
            strlen(cfg.name))
        invalid("expected a relative service name");
    bool range = false;
    for (int i = 2; i < argc; ++i) {
        const char *key = argv[i];
        if (!strcmp(key, "--demo")) {
            cfg.demo = true;
            continue;
        }
        if (++i == argc)
            invalid("missing option value");
        char *v = argv[i];
        if (!strcmp(key, "--budget"))
            cfg.budget = number(v, 1, 10000000);
        else if (!strcmp(key, "--probe"))
            cfg.probe = number(v, 1, 63);
        else if (!strcmp(key, "--first"))
            cfg.first = number(v, 1, 63);
        else if (!strcmp(key, "--trials"))
            cfg.trials = number(v, 1, MAX_TRIALS);
        else if (!strcmp(key, "--delay"))
            cfg.delay = number(v, 0, 100000);
        else if (!strcmp(key, "--settle"))
            cfg.settle = number(v, 0, 10000);
        else if (!strcmp(key, "--cpu"))
            cfg.cpu = number(v, 0, 63);
        else if (!strcmp(key, "--caller-cpu"))
            cfg.client_cpu = number(v, 0, 63);
        else if (!strcmp(key, "--tid"))
            cfg.tid = number(v, 1, 2147483647);
        else if (!strcmp(key, "--json"))
            cfg.json = v;
        else if (!strcmp(key, "--request"))
            decode(&cfg.request, v);
        else if (!strcmp(key, "--second"))
            decode(&cfg.second, v);
        else if (!strcmp(key, "--range")) {
            char *colon = strchr(v, ':');
            if (!colon)
                invalid("use --range LOW:HIGH");
            *colon = 0;
            cfg.low = number(v, 2, 63);
            cfg.high = number(colon + 1, cfg.low, 63);
            range = true;
        } else
            invalid("unknown option, see --help");
    }
    if (cfg.cpu == cfg.client_cpu)
        invalid("use two different CPUs");
    if (cfg.demo) {
        if (cfg.request.len || cfg.second.len)
            invalid("choose either --demo or raw bytes");
        uint16_t ping = PING;
        memcpy(cfg.second.bytes, &ping, sizeof ping);
        cfg.second.len = sizeof ping;
    } else {
        if (!cfg.request.len)
            invalid("missing --request");
        if (!cfg.second.len && range)
            invalid("range requires --second");
    }
}
static void timeout_handler(int sig)
{
    (void)sig;
    const char msg[] = "afterreply: stalled trial or connection\n";
    (void)write(STDERR_FILENO, msg, sizeof msg - 1);
    _exit(2);
}
static void describe(FILE *out, pid_t server)
{
    fprintf(out,
            "{\"version\":1,\"name\":\"%s\",\"checker\":%d,\"server\":%d,"
            "\"demo\":%s,\"probe\":%d,\"first\":%d,\"trials\":%d,\"budget_us\":%d,"
            "\"cpu\":%d,\"caller_cpu\":%d,\"delay_us\":%d,\"settle_ms\":%d,"
            "\"tid\":%d,\"low\":%d,\"high\":%d,\n",
            cfg.name, (int)getpid(), (int)server, cfg.demo ? "true" : "false", cfg.probe, cfg.first,
            cfg.trials, cfg.budget, cfg.cpu, cfg.client_cpu, cfg.delay, cfg.demo ? 0 : cfg.settle,
            cfg.tid, cfg.second.len ? cfg.low : 0, cfg.second.len ? cfg.high : 0);
    fputs("\"columns\":[\"priority\",\"trial\",\"reply_ns\",\"probe_ns\",\"second_ns\","
          "\"gap_ns\",\"crc32\",\"before\",\"after\",\"collected_ns\"],\"samples\":[\n",
          out);
}
int main(int argc, char **argv)
{
    parse(argc, argv);
    if (signal(SIGALRM, timeout_handler) == SIG_ERR)
        fail("signal");
    alarm(30);
    schedule_on(cfg.client_cpu, cfg.first);
    coid = name_open(cfg.name, 0);
    if (coid < 0)
        fail("name_open");
    struct _server_info info;
    if (ConnectServerInfo(0, coid, &info) != coid || info.pid == getpid() ||
        (info.flags & _NTO_COF_DEAD))
        invalid("expected a live separate service");
    server_pid = info.pid;
    FILE *out = cfg.json ? fopen(cfg.json, "w") : NULL;
    if (cfg.json && !out)
        fail("open JSON");
    if (out)
        describe(out, info.pid);
    printf("checker %d -> %s pid %d | probe %d | budget %d us\n", (int)getpid(), cfg.name,
           (int)info.pid, cfg.probe, cfg.budget);
    puts("  next   reply us    next us   probe us   service     misses  verdict");
    sem_t *all[] = {&ready, &start_probe, &probe_done, &start_next, &next_done};
    for (size_t i = 0; i < sizeof all / sizeof *all; ++i)
        CHECK(sem_init(all[i], 0, 0));
    int late = row(out);
    if (cfg.second.len)
        for (priority = cfg.low; priority <= cfg.high; ++priority)
            late += row(out);
    for (size_t i = 0; i < sizeof all / sizeof *all; ++i)
        CHECK(sem_destroy(all[i]));
    CHECK(name_close(coid));
    if (out) {
        fprintf(out, "\n],\"late\":%d,\"exit\":%d}\n", late, late ? 1 : 0);
        if (ferror(out) || fclose(out))
            fail("write JSON");
    }
    printf("%s | %d late | %d trials%s\n", late ? "LATE" : "OK", late,
           cfg.trials * (cfg.second.len ? cfg.high - cfg.low + 2 : 1),
           cfg.demo ? " | all CRCs verified" : "");
    return late ? 1 : 0;
}
