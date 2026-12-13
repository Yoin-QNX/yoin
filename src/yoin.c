/* yoin: measure what a QNX service costs other threads *after* it replies.
 *
 * One trial: a caller at priority `first` sends a request (MsgSend, read or write). As soon
 * as the reply arrives, the checker optionally makes a second caller send to the same
 * service, inspects the service's threads through /proc/<pid>/ctl, and releases a probe
 * thread on the service's CPU at priority `probe`. The probe wait is the time the service
 * keeps a task of that priority off the CPU after it has already answered. */
#include "common.h"
#include "protocol.h"
#include <devctl.h>
#include <fcntl.h>
#include <inttypes.h>
#include <signal.h>
#include <stdbool.h>
#include <sys/procfs.h>
#include <sys/states.h>
#include <unistd.h>

enum { MAX_BYTES = 1024, MAX_TRIALS = 1000, MAX_IO = 1 << 20, MAX_ROWS = 64 };
enum op { DEMO, RAW, READ_OP, WRITE_OP };
enum cause { CLEAR, INHERITED, BOOST, RAISED, OWN, UNATTRIBUTED, ELSEWHERE, UNKNOWN, NCAUSES };
static const char *const cause_names[] = {"clear", "inherited", "boost",     "raised",
                                          "own",   "other",     "elsewhere", "unknown"};

struct message {
    unsigned char bytes[MAX_BYTES];
    size_t len;
};
struct config {
    const char *target, *json;
    bool path, threads, sweep;
    enum op op;
    size_t io_bytes;
    int low, high, probe, first, trials, cpu, client_cpu, budget, delay, settle, kib;
    struct message request, second;
};
struct sample {
    uint64_t reply, wait, followup, gap, collected;
    uint32_t crc;
    int tid, prio, real, state, cpu, receiving, elsewhere;
    enum cause cause;
};
struct row_result {
    int priority, late, unclear;
    enum cause cause;
    struct sample first;
};

static struct config cfg = {.low = 28,
                            .high = 32,
                            .probe = 30,
                            .first = 31,
                            .trials = 10,
                            .budget = 1000,
                            .client_cpu = 1,
                            .settle = 10,
                            .kib = 512,
                            .threads = true};
static int coid = -1, second_fd = -1, ctl = -1, priority;
static pid_t server_pid;
static sem_t ready, start_probe, probe_done, start_next, next_done;
static uint64_t woke, next_time;
static unsigned char io_first[MAX_IO], io_second[MAX_IO];

static uint64_t now(void)
{
    struct timespec ts;
    CHECK(clock_gettime(CLOCK_MONOTONIC, &ts));
    return (uint64_t)ts.tv_sec * 1000000000u + ts.tv_nsec;
}
static void invalid(const char *message)
{
    fprintf(stderr, "yoin: %s\n", message);
    exit(2);
}

/* Table-driven CRC-32, independent of the recorder's bitwise implementation. */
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
    for (int n = 0; n < job->kib * (1024 / BLOCK); ++n)
        for (int i = 0; i < BLOCK; ++i)
            c = table[(c ^ job->bytes[i]) & 255] ^ (c >> 8);
    return ~c;
}

/* POSIX I/O on a resource manager: positional first, falling back for devices. */
static ssize_t io(int fd, unsigned char *buf)
{
    ssize_t n;
    if (cfg.op == READ_OP) {
        n = pread(fd, buf, cfg.io_bytes, 0);
        if (n < 0 && (errno == ESPIPE || errno == ENOSYS))
            n = read(fd, buf, cfg.io_bytes);
    } else {
        n = pwrite(fd, buf, cfg.io_bytes, 0);
        if (n < 0 && (errno == ESPIPE || errno == ENOSYS))
            n = write(fd, buf, cfg.io_bytes);
    }
    return n;
}

/* One timed call. `second` selects the second caller's message or connection. */
static uint64_t call(bool second)
{
    unsigned char reply[MAX_BYTES] = {0};
    const struct message *m = second ? &cfg.second : &cfg.request;
    uint64_t start = now();
    long status;
    if (cfg.path)
        status = io(second ? second_fd : coid, second ? io_second : io_first);
    else
        status = MsgSend(coid, m->bytes, m->len, reply, sizeof reply);
    uint64_t elapsed = now() - start;
    if (status == -1)
        fail(cfg.path ? (cfg.op == READ_OP ? "read" : "write") : "MsgSend");
    if (!cfg.path && status)
        invalid("service replied with a nonzero status");
    if (cfg.op == DEMO) {
        uint16_t expected = second ? PING : JOB;
        if (memcmp(reply, &expected, sizeof expected))
            invalid("unexpected reply from the recorder protocol");
    }
    return elapsed;
}

static void *next_caller(void *arg)
{
    (void)arg;
    schedule_on(cfg.client_cpu, priority);
    CHECK(sem_post(&ready));
    for (int i = 0; i < cfg.trials; ++i) {
        wait_for(&start_next);
        next_time = call(true);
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

/* Read every service thread's state and priorities from the process manager.
 * The holder is the highest-priority service thread that is running or ready.
 * `real_priority` is the priority a thread adopted on MsgReceive; `priority` is higher
 * only while something temporarily boosts it. */
static void inspect(struct sample *s)
{
    if (ctl < 0)
        return;
    procfs_status st;
    memset(&st, 0, sizeof st);
    st.tid = 1;
    int best = -1;
    while (devctl(ctl, DCMD_PROC_TIDSTATUS, &st, sizeof st, NULL) == EOK) {
        if (st.state == STATE_RECEIVE)
            ++s->receiving;
        if (st.state == STATE_RUNNING || st.state == STATE_READY) {
            if ((int)st.last_cpu != cfg.cpu && st.priority >= cfg.probe && server_pid != 1)
                s->elsewhere = 1;
            /* Prefer threads on the probe CPU, then higher priority. */
            int score = st.priority + ((int)st.last_cpu == cfg.cpu ? 256 : 0);
            if (score > best) {
                best = score;
                s->tid = (int)st.tid;
                s->prio = st.priority;
                s->real = st.real_priority;
                s->state = st.state;
                s->cpu = st.last_cpu;
            }
        }
        st.tid++;
    }
}

static enum cause classify(const struct sample *s, int second, bool late)
{
    if (ctl < 0)
        return late ? UNKNOWN : CLEAR;
    bool ahead = s->tid && s->prio >= cfg.probe && s->cpu == cfg.cpu;
    if (!ahead)
        return late ? UNATTRIBUTED : (s->elsewhere ? ELSEWHERE : CLEAR);
    if (s->prio > s->real)
        return second && s->prio == second && s->receiving == 0 ? BOOST : RAISED;
    /* A receiving thread adopts the sender's priority; the checker chose that priority. */
    return s->prio == cfg.first ? INHERITED : OWN;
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
        memset(s, 0, sizeof *s);
        alarm(30);
        struct job job = {.type = JOB, .kib = (uint16_t)cfg.kib};
        if (cfg.op == DEMO) {
            for (int j = 0; j < BLOCK; ++j)
                job.bytes[j] = (unsigned char)(17 * i + j + (i >> 8) * (j + 1));
            memcpy(cfg.request.bytes, &job, sizeof job);
            cfg.request.len = sizeof job;
        }
        THREAD(pthread_setschedprio(pthread_self(), cfg.first));
        uint64_t start = now();
        s->reply = call(false);
        uint64_t returned = now();
        while (now() - returned < (uint64_t)cfg.delay * 1000) {
        }
        if (priority) {
            /* Both callers share this CPU. Step just below the second caller so it runs
             * first and blocks; anything lower (a console driver, say) cannot delay our
             * return and with it the probe release. */
            THREAD(pthread_setschedprio(pthread_self(), priority > 1 ? priority - 1 : 1));
            CHECK(sem_post(&start_next));
            THREAD(pthread_setschedprio(pthread_self(), cfg.first));
        }
        inspect(s);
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
        s->cause = classify(s, priority, s->wait > (uint64_t)cfg.budget * 1000);
        if (cfg.op == DEMO) {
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
static struct row_result rows[MAX_ROWS];
static int nrows;

static void row(FILE *out)
{
    uint64_t reply[MAX_TRIALS], wait[MAX_TRIALS], followup[MAX_TRIALS];
    struct row_result *r = &rows[nrows++];
    int counts[NCAUSES] = {0}, any[NCAUSES] = {0};
    r->priority = priority;
    measure(samples);
    for (int i = 0; i < cfg.trials; ++i) {
        struct sample *s = &samples[i];
        reply[i] = s->reply;
        wait[i] = s->wait;
        followup[i] = s->followup;
        bool late = wait[i] > (uint64_t)cfg.budget * 1000;
        r->late += late;
        /* A task released at the reply would have run no later than the probe, so it
         * waited at most gap + wait. Within the budget the trial is OK; beyond it the
         * probe was released too late to tell. */
        if (!late && (s->gap + s->wait > (uint64_t)cfg.budget * 1000 || s->cause == ELSEWHERE))
            ++r->unclear;
        ++any[s->cause];
        if (late)
            ++counts[s->cause];
        if (out)
            fprintf(out,
                    "%s[%d,%d,%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%" PRIu64 ",%u,%" PRIu64
                    ",%d,%d,%d,%d,%d,%d,%d]",
                    nrows > 1 || i ? ",\n" : "", priority, i, s->reply, s->wait, s->followup,
                    s->gap, s->crc, s->collected, s->tid, s->prio, s->real, s->state, s->cpu,
                    s->receiving, s->elsewhere);
    }
    /* Name a cause only when something went wrong: late trials, else unclear ones. */
    r->cause = CLEAR;
    if (r->late || r->unclear) {
        int *tally = r->late ? counts : any;
        if (!r->late)
            r->cause = any[ELSEWHERE] ? ELSEWHERE : CLEAR;
        else
            for (int c = 1; c < NCAUSES; ++c)
                if (tally[c] > tally[r->cause] || (r->cause == CLEAR && tally[c]))
                    r->cause = (enum cause)c;
    }
    r->first = samples[0];

    char label[16], second[24], holder[24] = "-";
    for (int i = 0; i < cfg.trials && (r->late || r->unclear); ++i)
        if (samples[i].cause == r->cause && samples[i].tid) {
            snprintf(holder, sizeof holder, "t%d P%d", samples[i].tid, samples[i].prio);
            r->first = samples[i];
            break;
        }
    snprintf(label, sizeof label, "%d", priority);
    snprintf(second, sizeof second, "%.1f", median(followup));
    double reply_us = median(reply), wait_us = median(wait);
    printf("%6s %10.1f %10s %10.1f  %-10s %-10s %3d/%-4d %s\n", priority ? label : "none",
           reply_us, priority ? second : "-", wait_us, holder,
           r->cause == CLEAR ? "-" : cause_names[r->cause], r->late, cfg.trials,
           r->late ? "LATE" : r->unclear ? "UNCLEAR" : "OK");
    fflush(stdout);
}

static void explain(void)
{
    bool shown[NCAUSES] = {0};
    for (int k = 0; k < nrows; ++k) {
        struct row_result *r = &rows[k];
        if (!r->late && !r->unclear)
            continue;
        if (shown[r->cause])
            continue;
        shown[r->cause] = true;
        int tid = r->first.tid, prio = r->first.prio, real = r->first.real;
        switch (r->cause) {
        case INHERITED:
            printf("Cause:  service thread %d kept running at priority %d after MsgReply, the\n"
                   "        priority of the request it had already answered. QNX gives a receiving\n"
                   "        thread the sender's priority; replying does not take it back. A task\n"
                   "        at priority %d on CPU %d waited for work no caller was waiting for.\n"
                   "Fix:    run post-reply work on a worker at a deliberate priority, or lower the\n"
                   "        priority after replying and keep a thread receiving.\n",
                   tid, prio, cfg.probe, cfg.cpu);
            break;
        case BOOST:
            printf("Cause:  service thread %d was busy at priority %d instead of %d because a\n"
                   "        request at %d arrived while no service thread was waiting in\n"
                   "        MsgReceive. QNX raised the busy thread to the sender's priority\n"
                   "        (server boost), and the probe at %d could not run.\n"
                   "Fix:    keep a thread receive-blocked and do the work on a separate worker.\n",
                   tid, prio, real, r->priority, cfg.probe);
            break;
        case RAISED:
            printf("Cause:  service thread %d was temporarily raised from %d to %d by another\n"
                   "        thread (for example mutex priority inheritance), ahead of the probe.\n",
                   tid, real, prio);
            break;
        case OWN:
            printf("Cause:  service thread %d runs at its own priority %d, at or above the probe.\n"
                   "        This is a priority assignment, not inheritance.\n",
                   tid, prio);
            break;
        case UNATTRIBUTED:
            printf("Cause:  no service thread was ready at or above priority %d when the probe\n"
                   "        was released. Something else on CPU %d delayed it.\n",
                   cfg.probe, cfg.cpu);
            break;
        case ELSEWHERE:
            printf("Unclear: the service was busy on another CPU while the probe watched CPU %d.\n"
                   "        Pin the service (on -C %d) or choose --cpu to match it.\n",
                   cfg.cpu, cfg.cpu);
            break;
        case UNKNOWN:
            printf("Cause:  unknown, thread inspection was unavailable (needs /proc access).\n");
            break;
        case CLEAR:
            printf("Unclear: the probe was released too late after the reply; added to its wait,\n"
                   "        that exceeds the budget, so an earlier task could have been late.\n"
                   "        Rerun with --delay 0 on a quiet system.\n");
            break;
        default:
            break;
        }
    }
}

static void usage(void)
{
    puts("yoin TARGET [options]   measure what a QNX service costs others after it replies\n"
         "TARGET\n"
         "  NAME            a local name_attach service (/dev/name/local/NAME)\n"
         "  /PATH           a resource manager or file, used with --read or --write\n"
         "Request\n"
         "  --demo          yoin-recorder protocol with checksum verification\n"
         "  --kib N         demo work size in KiB (512)\n"
         "  --request HEX   raw first message for a NAME service (1..1024 bytes)\n"
         "  --second HEX    raw message for the second caller; enables the sweep\n"
         "  --read N        read N bytes from /PATH (second caller uses its own open)\n"
         "  --write N       write N bytes to /PATH at offset 0\n"
         "Timing\n"
         "  --budget US     longest acceptable probe wait (1000)\n"
         "  --probe P       probe priority (30)      --first P   first caller priority (31)\n"
         "  --range LO:HI   second caller priorities (28:32); --range 0:0 disables the sweep\n"
         "  --trials N      trials per row (10)      --delay US  wait after reply (0)\n"
         "  --cpu N         probe CPU, must be the service's CPU (0)\n"
         "  --caller-cpu N  CPU for both callers (1)\n"
         "  --settle MS     pause after each non-demo trial (10)\n"
         "  --no-threads    skip /proc thread inspection\n"
         "  --json PATH     write every trial and the verdict\n"
         "Exit 0 within budget, 1 late, 2 error, 3 unclear (probe could not see the service).");
}
static int number(const char *s, int low, int high)
{
    if (!*s || strspn(s, "0123456789") != strlen(s) || strlen(s) > 9)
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
    cfg.target = argv[1];
    cfg.path = cfg.target[0] == '/';
    if (!*cfg.target || strlen(cfg.target) > 200 || strstr(cfg.target, "..") ||
        strspn(cfg.target, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_./-") !=
            strlen(cfg.target))
        invalid("expected a service NAME or an absolute /PATH");
    bool range = false, demo = false, kib = false;
    int ops = 0;
    for (int i = 2; i < argc; ++i) {
        const char *key = argv[i];
        if (!strcmp(key, "--demo")) {
            demo = true;
            continue;
        }
        if (!strcmp(key, "--no-threads")) {
            cfg.threads = false;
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
            cfg.first = number(v, 2, 63);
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
        else if (!strcmp(key, "--kib")) {
            cfg.kib = number(v, 1, MAX_KIB);
            kib = true;
        } else if (!strcmp(key, "--json"))
            cfg.json = v;
        else if (!strcmp(key, "--request"))
            decode(&cfg.request, v);
        else if (!strcmp(key, "--second"))
            decode(&cfg.second, v);
        else if (!strcmp(key, "--read") || !strcmp(key, "--write")) {
            cfg.op = key[2] == 'r' ? READ_OP : WRITE_OP;
            cfg.io_bytes = (size_t)number(v, 1, MAX_IO);
            ++ops;
        } else if (!strcmp(key, "--range")) {
            char *colon = strchr(v, ':');
            if (!colon)
                invalid("use --range LOW:HIGH");
            *colon = 0;
            if (!strcmp(v, "0") && !strcmp(colon + 1, "0")) {
                cfg.low = cfg.high = 0;
            } else {
                cfg.low = number(v, 2, 63);
                cfg.high = number(colon + 1, cfg.low, 63);
            }
            range = true;
        } else
            invalid("unknown option, see --help");
    }
    if (cfg.cpu == cfg.client_cpu)
        invalid("use two different CPUs");
    if (cfg.path) {
        if (ops != 1 || demo || cfg.request.len || cfg.second.len)
            invalid("a /PATH target needs exactly one of --read N or --write N");
        cfg.sweep = cfg.low != 0;
    } else if (demo) {
        if (cfg.request.len || cfg.second.len || ops)
            invalid("choose either --demo or raw bytes");
        cfg.op = DEMO;
        uint16_t ping = PING;
        memcpy(cfg.second.bytes, &ping, sizeof ping);
        cfg.second.len = sizeof ping;
        cfg.sweep = cfg.low != 0;
    } else {
        if (ops)
            invalid("--read and --write need a /PATH target");
        if (!cfg.request.len)
            invalid("missing --request (or use --demo)");
        if (!cfg.second.len && range && cfg.low)
            invalid("--range requires --second for raw requests");
        cfg.op = RAW;
        cfg.sweep = cfg.second.len && cfg.low != 0;
    }
    if (kib && cfg.op != DEMO)
        invalid("--kib applies to --demo only");
    if (cfg.op == WRITE_OP)
        for (size_t i = 0; i < cfg.io_bytes; ++i)
            io_first[i] = io_second[i] = (unsigned char)(i * 31 + 7);
}
static void timeout_handler(int sig)
{
    (void)sig;
    const char msg[] = "yoin: stalled trial or connection\n";
    (void)write(STDERR_FILENO, msg, sizeof msg - 1);
    _exit(2);
}
static void open_target(void)
{
    if (cfg.path) {
        int flags = cfg.op == READ_OP ? O_RDONLY : O_WRONLY;
        coid = open(cfg.target, flags);
        if (coid < 0)
            fail(cfg.target);
        if (cfg.sweep && (second_fd = open(cfg.target, flags)) < 0)
            fail(cfg.target);
    } else {
        coid = name_open(cfg.target, 0);
        if (coid < 0)
            fail("name_open");
    }
    /* In QNX a file descriptor is a connection ID, so both kinds identify the server. */
    struct _server_info info;
    if (ConnectServerInfo(0, coid, &info) != coid || info.pid == getpid() ||
        (info.flags & _NTO_COF_DEAD))
        invalid("expected a live service in another process");
    server_pid = info.pid;
    if (cfg.threads) {
        char p[48];
        snprintf(p, sizeof p, "/proc/%d/ctl", (int)server_pid);
        ctl = open(p, O_RDONLY);
        if (ctl < 0) {
            snprintf(p, sizeof p, "/proc/%d/as", (int)server_pid);
            ctl = open(p, O_RDONLY);
        }
        if (ctl < 0)
            fprintf(stderr, "yoin: cannot inspect service threads (%s); causes unknown\n",
                    strerror(errno));
    }
}
static const char *op_name(void)
{
    return (const char *[]){"demo", "raw", "read", "write"}[cfg.op];
}
static void describe(FILE *out)
{
    fprintf(out,
            "{\"tool\":\"yoin\",\"version\":2,\"target\":\"%s\",\"op\":\"%s\",\"bytes\":%zu,"
            "\"kib\":%d,\"checker\":%d,\"server\":%d,\"probe\":%d,\"first\":%d,\"trials\":%d,"
            "\"budget_us\":%d,\"cpu\":%d,\"caller_cpu\":%d,\"delay_us\":%d,\"settle_ms\":%d,"
            "\"threads\":%s,\"low\":%d,\"high\":%d,\n",
            cfg.target, op_name(),
            cfg.op == RAW ? cfg.request.len : cfg.op == DEMO ? sizeof(struct job) : cfg.io_bytes,
            cfg.op == DEMO ? cfg.kib : 0, (int)getpid(), (int)server_pid, cfg.probe, cfg.first,
            cfg.trials, cfg.budget, cfg.cpu, cfg.client_cpu, cfg.delay,
            cfg.op == DEMO ? 0 : cfg.settle, ctl >= 0 ? "true" : "false",
            cfg.sweep ? cfg.low : 0, cfg.sweep ? cfg.high : 0);
    fputs("\"columns\":[\"priority\",\"trial\",\"reply_ns\",\"probe_ns\",\"second_ns\","
          "\"gap_ns\",\"crc32\",\"collected_ns\",\"tid\",\"prio\",\"real\",\"state\",\"cpu\","
          "\"receiving\",\"elsewhere\"],\"samples\":[\n",
          out);
}
int main(int argc, char **argv)
{
    parse(argc, argv);
    if (signal(SIGALRM, timeout_handler) == SIG_ERR)
        fail("signal");
    alarm(30);
    schedule_on(cfg.client_cpu, cfg.first);
    open_target();
    FILE *out = cfg.json ? fopen(cfg.json, "w") : NULL;
    if (cfg.json && !out)
        fail("open JSON");
    if (out)
        describe(out);
    printf("yoin | %s (pid %d) | %s | probe P%d on CPU %d | budget %d us\n", cfg.target,
           (int)server_pid, op_name(), cfg.probe, cfg.cpu, cfg.budget);
    puts("  next   reply us    next us   probe us  holder     cause      misses  verdict");
    sem_t *all[] = {&ready, &start_probe, &probe_done, &start_next, &next_done};
    for (size_t i = 0; i < sizeof all / sizeof *all; ++i)
        CHECK(sem_init(all[i], 0, 0));
    row(out);
    if (cfg.sweep)
        for (priority = cfg.low; priority <= cfg.high; ++priority)
            row(out);
    alarm(0);
    for (size_t i = 0; i < sizeof all / sizeof *all; ++i)
        CHECK(sem_destroy(all[i]));
    int late = 0, unclear = 0, total = nrows * cfg.trials;
    for (int k = 0; k < nrows; ++k) {
        late += rows[k].late;
        unclear += rows[k].unclear;
    }
    int code = late ? 1 : unclear ? 3 : 0;
    if (out) {
        fputs("\n],\"rows\":[", out);
        for (int k = 0; k < nrows; ++k)
            fprintf(out, "%s{\"priority\":%d,\"late\":%d,\"unclear\":%d,\"cause\":\"%s\"}",
                    k ? "," : "", rows[k].priority, rows[k].late, rows[k].unclear,
                    cause_names[rows[k].cause]);
        fprintf(out, "],\"late\":%d,\"unclear\":%d,\"exit\":%d}\n", late, unclear, code);
        if (ferror(out) || fclose(out))
            fail("write JSON");
    }
    if (late)
        printf("LATE: %d of %d probes waited longer than %d us.%s\n", late, total, cfg.budget,
               cfg.op == DEMO ? " All checksums verified." : "");
    else if (unclear)
        printf("UNCLEAR: %d of %d trials could not observe the service.\n", unclear, total);
    else
        printf("OK: all %d probes ran within %d us.%s\n", total, cfg.budget,
               cfg.op == DEMO ? " All checksums verified." : "");
    explain();
    if (cfg.path)
        close(second_fd);
    if (cfg.path)
        close(coid);
    else
        CHECK(name_close(coid));
    return code;
}
