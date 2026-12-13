# Yoin

**Detect the hidden real-time cost of faster QNX services.**

**The reply got 37× faster. Another task waited 4.1 ms.**

A recorder service on QNX 8.0 started acknowledging each request first and checksumming afterwards. Its reply time fell from 4.18 ms to 0.11 ms, and every checksum still passed. But a task at priority 30 on the same CPU now waited 4.09 ms instead of 0.08 ms, in every trial. A latency test approves that change. Yoin fails it, and names the cause:

```text
yoin | reply-first (pid 360466) | demo | probe P30 on CPU 0 | budget 1000 us
  next   reply us    next us   probe us  holder     cause      misses  verdict
  none      112.6          -     4087.3  t1 P31     inherited   10/10   LATE
    32      124.7     4158.0     4086.0  t1 P32     boost       10/10   LATE
LATE: 60 of 60 probes waited longer than 1000 us. All checksums verified.
Cause:  service thread 1 kept running at priority 31 after MsgReply, the
        priority of the request it had already answered. ...
```

*Yoin* (余韻) is the Japanese word for the resonance that lingers after a bell has stopped. On QNX, a service's priority can linger the same way after it replies.

## Why this happens on QNX

When a QNX service receives a message, its thread takes the sender's priority. [MsgReply](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreply.html) does not take it back. Any work the thread does after replying runs at the priority of a caller who is no longer waiting. The QNX Getting Started guide calls this incorrect and suggests lowering the priority after the reply. That fix can fail too: if the next request arrives while no thread is waiting in `MsgReceive`, the kernel applies [server boost](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.sys_arch/topic/ipc_Server_boost.html) and raises the busy thread again.

Neither effect shows up in the service's own timing or in its caller's latency. It shows up as a delay for some *other* task.

## What Yoin does

`yoin` runs on the QNX target as a separate process and treats the service as a black box.

1. It sends a request to the service, at priority 31 from CPU 1, and times the reply.
2. The moment the reply returns, it releases a probe thread at priority 30 pinned to the service's CPU. It measures how long the probe waits to run.
3. While the probe waits, it reads the service's threads from `/proc/<pid>/ctl` (`DCMD_PROC_TIDSTATUS`). It records which thread is busy on that CPU, at what priority and base priority, and whether any thread is still receive-blocked.
4. It repeats this with a second caller arriving at each priority from 28 to 32.
5. It fails (exit 1) if any probe waited longer than the budget. It names the cause: **inherited** (priority kept after MsgReply), **boost** (server boost), **raised** or **own** priority. It also gives the fix.

It works with any service an application can reach:

- `name_attach` services, by name with raw request bytes (`--request HEX`);
- resource managers and files, by path (`/dev/...`, `--read N` or `--write N`);
- the included recorder (`--demo`), which also verifies a CRC-32 for every request.

On the host, `scripts/yoin.py` recomputes every verdict from the raw trials. It compares two captures and fails a build when a change adds late probes. It also renders the interactive report.

## Results on QNX 8.0

All four versions of the recorder do the same CRC-32 over 512 KiB per request. Each cell counts late probes out of 10. Results are from QNX OS 8.0.0 on two x86_64 QEMU/KVM CPUs.

```text
Strategy           Reply us   Probe us   one   28   29   30   31   32  Cause
reply-after-work      4175.1       75.7     0    0    0    0    0    0  -
reply-first            112.6     4087.3    10   10   10   10   10   10  boost, inherited
reset                   98.2       31.8     0    0    0   10   10   10  boost
worker                 101.1       31.1     0    0    0    0    0    0  -
240 trials, every checksum verified on QNX and on this host
```

- **reply-first** keeps the caller's priority 31 after replying.
- **reset** lowers the thread to 10 after replying, which is the documented fix. It passes until a second caller at 30 or above arrives while the thread is busy. Then server boost lifts it back to 30 and the probe waits again.
- **worker** hands the work to a separate thread at priority 10 and keeps the receiving thread free. It is the only fast version that passes.

Two checks would fail if the diagnosis were wrong. With the caller at 40, the busy thread was found at 40 in 5 of 5 trials. With the probe moved from 30 to 32, the late rows moved to 32 only.

The **reply-first** and **reset** versions are regressions we wrote on purpose, following the QNX documentation. We did not find this bug in third-party code. Yoin reported **no** false positives on nine unmodified services: procnto (`/dev/null`, `/dev/zero`, shared memory), `random`, `devb-eide` with QNX6, a FIFO, `devc-pty`, the QNX manual's `name_attach` server, and QNX's open-source [QPP](https://github.com/qnx/qnx-posix-publish-subscribe) publish/subscribe service.

[Open the interactive report](#see-the-report) · [How the measurement works](docs/METHOD.md) · [Codelab](docs/CODELAB.md) · [Raw evidence](docs/evidence/)

## See the report

You need Python 3.10+ and Make; no QNX is required.

```bash
make report
```

Open `build/report.html`. The command validates every capture in [docs/evidence](docs/evidence/) and builds a single self-contained page. It shows a timeline of where the time went, the full priority sweep and the diagnosis checks. Select any grid cell to inspect it.

## Run it on QNX

You need:

- a Linux host with Bash, Python 3.10+, Make, QEMU x86_64 and a writable `/dev/kvm`;
- an installed, licensed [QNX SDP 8.0](https://qnx.software/en/developers/get-started/qnx-everywhere) with the x86_64 target and `mkqnximage`.

We tested with SDP 8.0.6 and QEMU 8.2.2 on Ubuntu 24.04 under WSL2.

```bash
source ~/qnx800/qnxsdp-env.sh
make
make demo
```

`make` builds `build/x86_64/yoin` and `build/x86_64/yoin-recorder` with `qcc -Vgcc_ntox86_64`. `make demo` builds a QNX image and boots it in QEMU over a serial console. It runs the four strategies and saves the console log, JSON and guest exit codes to a new `build/run.*` folder. Then it prints the table and writes `build/report.html`.

`make test` takes about a minute and does everything `make demo` does, plus:

- the two diagnosis checks;
- the timing audit;
- the nine unmodified services;
- nine invalid inputs;
- the host unit tests.

It fails if the expected pattern changes. To include QPP, `scripts/qpp.sh` fetches it at a pinned commit and builds it locally.

The VM lives in `~/yoin-vm`; set `QNX_VM_DIR` to use another directory. The disk runs in snapshot mode.

## Check your own service

Boot an interactive guest with `./scripts/vm-create.sh` and `./scripts/vm-run.sh`, then run inside QNX:

```sh
yoin my_service --request 0102a0f0 --second 0102a0f1 --cpu 0 --json /tmp/my.json
yoin /dev/my_resmgr --write 4096
```

- Run a test instance. Yoin sends real requests, and `--write` writes to offset 0.
- Pin the service to the probe CPU with `on -C 0` or its own run mask.
- Set `--budget` to the longest delay your priority-30 work can tolerate. Use `--probe` and `--first` to match your system's real priorities.
- Yoin needs to read `/proc/<pid>/ctl` to name a cause. Without it, a late result is reported with cause `unknown`.

| Exit | Meaning |
| --- | --- |
| 0 | every probe ran within budget |
| 1 | at least one probe was late; the cause and fix are printed |
| 2 | input, IPC, scheduling or verification error |
| 3 | unclear: the probe was released too late, or the service was busy on another CPU |

## Fail a build on a timing regression

Compare two captures with the same trial count and settings. The comparison exits 1 if any row has more late probes, even when that row already had misses or another row improved. It also exits 1 if a passing run becomes unclear.

```bash
python3 scripts/yoin.py compare docs/evidence/reply-after-work.json docs/evidence/reply-first.json
```

```text
REGRESSION: reply 4175 → 113 µs (37× faster); probe 76 → 4087 µs. New late rows: one caller, second at P28, ...
```

Or boot QEMU and test two builds of a service in one step:

```bash
python3 scripts/run.py gate --before "yoin-recorder rec --reply-after-work" \
    --after "yoin-recorder rec --reply-first" -- rec --demo
```

`--markdown` and `build/run.*/compare.md` give a table you can paste into a pull request. The [GitHub workflow](.github/workflows/host.yml) runs the host tests against the saved evidence. The QEMU gate needs a licensed SDP, so it belongs on a self-hosted runner.

[Codelab](docs/CODELAB.md) · [Method and limits](docs/METHOD.md) · [Submission notes](docs/SUBMISSION.md) · [MIT licence](LICENSE)
