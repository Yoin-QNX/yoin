/* yoin-recorder: a demo event-recorder service with four reply strategies.
 *
 * A high-priority client hands over an event. The recorder checksums the buffered
 * record (CRC-32 over `kib` KiB) and keeps the result for collection. The strategies
 * differ only in *when* the checksum runs relative to MsgReply, and on which thread.
 * The `--reply-first` and `--reset` variants are deliberate regressions used to show
 * what Yoin detects; they are not bugs found in third-party code. */
#include "common.h"
#include "protocol.h"
#include <stdbool.h>
#include <sys/iomsg.h>
#include <unistd.h>

enum strategy { BEFORE, EARLY, RESET, WORKER };
enum { BASE = 10 };
static sem_t pending, complete;
static struct job input;
static uint32_t crc;

/* Bitwise CRC-32 (IEEE) of `kib` KiB made from repeated copies of a 32-byte record. */
static void calculate(void)
{
    uint32_t value = UINT32_MAX;
    for (int n = 0; n < input.kib * (1024 / BLOCK); ++n)
        for (int i = 0; i < BLOCK; ++i) {
            value ^= input.bytes[i];
            for (int b = 0; b < 8; ++b)
                value = (value >> 1) ^ (0xedb88320u & (0u - (value & 1u)));
        }
    crc = ~value;
}

static void *worker(void *unused)
{
    (void)unused;
    schedule_on(0, BASE);
    for (;;) {
        wait_for(&pending);
        calculate();
        CHECK(sem_post(&complete));
    }
    return NULL;
}

int main(int argc, char **argv)
{
    enum strategy mode;
    if (argc != 3) {
        fputs("usage: yoin-recorder NAME --reply-after-work|--reply-first|--reset|--worker\n",
              stderr);
        return 2;
    }
    if (!strcmp(argv[2], "--reply-after-work"))
        mode = BEFORE;
    else if (!strcmp(argv[2], "--reply-first"))
        mode = EARLY;
    else if (!strcmp(argv[2], "--reset"))
        mode = RESET;
    else if (!strcmp(argv[2], "--worker"))
        mode = WORKER;
    else {
        fputs("Unknown strategy\n", stderr);
        return 2;
    }

    schedule_on(0, BASE);
    if (mode == WORKER) {
        pthread_t thread;
        CHECK(sem_init(&pending, 0, 0));
        CHECK(sem_init(&complete, 0, 0));
        THREAD(pthread_create(&thread, NULL, worker, NULL));
    }
    name_attach_t *a = name_attach(NULL, argv[1], 0);
    if (!a)
        fail("name_attach");
    int owner = -1;
    printf("Ready %s %s pid=%d\n", argv[1], argv[2], (int)getpid());
    fflush(stdout);
    for (;;) {
        union {
            struct _pulse pulse;
            struct job job;
            uint16_t type;
        } m;
        struct _msg_info info;
        rcvid_t id = MsgReceive(a->chid, &m, sizeof m, &info);
        if (id < 0) {
            if (errno == EINTR)
                continue;
            fail("MsgReceive");
        }
        if (id == 0) {
            if (m.pulse.code == _PULSE_CODE_DISCONNECT) {
                if (owner == m.pulse.scoid) {
                    if (mode == WORKER)
                        wait_for(&complete);
                    owner = -1;
                }
                ConnectDetach(m.pulse.scoid);
            }
            continue;
        }
        if (info.srcmsglen < (ssize_t)sizeof m.type) {
            MsgError(id, EINVAL);
        } else if (m.type == PING) {
            MsgReply(id, 0, &m.type, sizeof m.type);
        } else if (m.type == RESULT && owner == info.scoid) {
            if (mode == WORKER)
                wait_for(&complete);
            owner = -1;
            MsgReply(id, 0, &crc, sizeof crc);
        } else if (m.type == JOB && info.srcmsglen == sizeof input && m.job.kib >= 1 &&
                   m.job.kib <= MAX_KIB) {
            if (owner != -1) {
                MsgError(id, EBUSY);
                continue;
            }
            owner = info.scoid;
            input = m.job;
            if (mode == BEFORE)
                calculate();
            MsgReply(id, 0, &m.type, sizeof m.type);
            if (mode == RESET)
                THREAD(pthread_setschedprio(pthread_self(), BASE));
            if (mode == WORKER)
                CHECK(sem_post(&pending));
            else if (mode != BEFORE)
                calculate();
        } else {
            MsgError(id, ENOSYS);
        }
    }
}
