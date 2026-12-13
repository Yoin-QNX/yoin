# How Yoin measures, and where it stops

## The question

A QNX service has replied. For how long does it keep a CPU busy at or above the priority of some other task that needs that CPU? A latency test cannot answer this, because the caller is no longer waiting. Yoin answers it by placing a task of its own there, a *probe*, and timing how long the probe waits to run.

## One trial

The checker is a separate process. It owns every clock, thread and verdict; the service is only reached through its normal interface.

1. **Connect.** The checker opens a `name_attach` service with `name_open`, or a path with `open`, and finds the server's PID with `ConnectServerInfo`. It refuses to run if the server and the checker are the same process. It opens `/proc/<pid>/ctl` (falling back to `/proc/<pid>/as`) to read the service's threads.
2. **Call.** The first caller runs at `--first` (31), pinned to `--caller-cpu` (1) with `ThreadCtl(_NTO_TCTL_RUNMASK)`, under `SCHED_FIFO`. It times one synchronous request: `MsgSend`, `read` or `write`.
3. **Second caller (sweep rows only).** Right after the reply, the checker lowers itself to just below the second caller's priority and wakes it. The second caller is on the same CPU, so it runs first and sends its request; once it blocks, the checker gets the CPU back at its own priority.
4. **Snapshot.** The checker walks the service's threads with `devctl(DCMD_PROC_TIDSTATUS)`. It records the busy thread on the probe CPU (running or ready, highest priority), its `priority` and `real_priority`, and how many threads are blocked in `MsgReceive`.
5. **Probe.** It reads `CLOCK_MONOTONIC` and posts a semaphore. The probe thread, at `--probe` (30) and pinned to `--cpu` (0), reads the same clock when it runs. The difference is the **probe wait**. The time from the reply to the release is the **gap**.
6. **Verify.** In demo mode the checker then asks the recorder for the CRC-32 and compares it with its own table-driven CRC. The host recomputes it again with Python's `zlib`.

### Verdict per trial

| Condition | Verdict |
| --- | --- |
| probe wait > budget | **late** |
| gap + probe wait > budget, but not late | **unclear** |
| a service thread at or above the probe was busy on another CPU | **unclear** |
| otherwise | **OK** |

The middle rule is a bound, not a heuristic. Consider a task at the probe's priority that became ready at the moment of the reply. It would be ahead of the probe in the same FIFO queue, so it would have run no later than the probe did. Its wait is therefore at most gap + probe wait. If that is within budget, the trial is OK. If the probe alone exceeds it, the trial is late. In between, Yoin says it cannot tell.

The run exits 1 if any trial was late, 3 if none was late but some were unclear, 2 on any error, and 0 otherwise. A single late trial fails the run; tables show medians only for reading.

### Naming the cause

The cause comes from the snapshot taken just before the probe is released, using the thread that is busy ahead of the probe on its CPU.

| Cause | Rule | Meaning |
| --- | --- | --- |
| `inherited` | priority = real priority = the first caller's priority | The thread adopted the caller's priority on `MsgReceive` and is still using it after `MsgReply`. |
| `boost` | priority > real priority, equal to the second caller's, and no thread in `MsgReceive` | Server boost: a request arrived while nobody was receiving, so the kernel raised a busy thread. |
| `raised` | priority > real priority otherwise | Temporarily raised by something else, for example a mutex. |
| `own` | priority = real priority ≠ the first caller's | The thread's own priority is at or above the probe's. |
| `other` | no service thread busy ahead of the probe | Something outside the service delayed the probe. |
| `unknown` | `/proc` not readable | Late, but the cause cannot be inspected. |

**Why `real_priority` is not the base priority.** On QNX 8.0 we found that `real_priority` changes to the sender's priority when a thread receives a message. It records the inherited priority, not the thread's original one. Only a temporary boost on top of that makes `priority > real_priority`. Our first version treated `real_priority` as the base priority, and it labelled the reply-first case `own`. The rules above follow what QNX actually reports, and two experiments check them:

- **Caller at 40** (`inherit-40.json`). If the busy thread's priority comes from the caller, it must follow the caller. It did: it was at 40 in 5 of 5 trials, cause `inherited`.
- **Probe at 32** (`shift.json`). If server boost is the cause, late rows must start where the second caller reaches the probe's priority. With the probe at 30, the reset strategy went late from a second caller at 30. With the probe at 32, it went late only at 32.

## The four recorder strategies

`yoin-recorder` does the same work in all four: a CRC-32 over 512 KiB (`--kib`) for each job. Its threads start at priority 10 and are pinned to CPU 0.

| Strategy | Order | What Yoin sees |
| --- | --- | --- |
| `--reply-after-work` | checksum, then `MsgReply` | slow reply, probe prompt |
| `--reply-first` | `MsgReply`, then checksum on the receiving thread | fast reply, probe waits for the whole checksum (`inherited`) |
| `--reset` | `MsgReply`, `pthread_setschedprio(10)`, checksum | passes alone; late when a second caller at ≥ 30 arrives (`boost`) |
| `--worker` | `MsgReply`, hand the job to a worker at 10 | fast reply, probe prompt, receiver stays free |

`--reply-first` and `--reset` are **deliberate regressions**, written to reproduce two situations the QNX documentation describes:

- the [priority inheritance trick](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.getting_started/topic/s1_msg_Priority_inheritance_trick.html) in the Getting Started guide;
- [server boost](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.sys_arch/topic/ipc_Server_boost.html) in the System Architecture guide.

They are not bugs found in someone else's code.

## Unmodified services

`make test` runs Yoin, unchanged, against nine services we did not write or modify. All nine passed, with 30 trials each and no false positives:

- procnto (`/dev/null`, `/dev/zero`, `/dev/shmem`);
- `random` (`/dev/urandom`);
- `devb-eide` with a QNX6 file system;
- a FIFO;
- `devc-pty`;
- the `name_attach` server from the QNX C Library Reference, compiled locally and not redistributed;
- [QPP](https://github.com/qnx/qnx-posix-publish-subscribe), QNX's open-source publish/subscribe resource manager, built from a pinned commit by `scripts/qpp.sh`.

This shows that Yoin does not raise alarms on well-behaved services. It does **not** show that Yoin found a real defect in them; it did not.

## What we fixed in our own method

| Problem found | Effect | Fix and regression check |
| --- | --- | --- |
| The probe was released 200 µs after the reply by default. | About 200 µs of post-reply interference went unmeasured. With 1.1 ms of post-reply work, 10 of 10 trials were late at 0 µs, but at 200 µs a 0.9 ms median passed. | Default `--delay 0`. The rule above reports these trials as unclear. See `borderline*.json` and `test_old_release_delay_missed_a_late_service`. |
| In sweep rows the checker dropped to priority 1 to let the second caller go first. | Behind the serial console driver, the first trial of each row released the probe up to 1.6 ms late, under-reporting its wait. | Step to just below the second caller. Worst gap in the published run is 119 µs. |
| `real_priority` was read as the base priority. | `inherited` was mislabelled `own`. | The rules above, checked by the caller-at-40 experiment. |
| No way to tell "fine" from "could not see". | A service busy on another CPU looked clean. | Exit 3 (`unclear`) and the `elsewhere` cause. |
| Reading `/proc` might itself delay the service. | Possible under-reporting. | A/B run with `--no-threads`: 4100 µs vs 4135 µs median probe wait, which is within noise. |

## Options

Run `yoin --help` on QNX for the full list. A NAME is relative to `/dev/name/local`; a `/PATH` is opened like any file.

| Option | Default | Meaning |
| --- | --- | --- |
| `--demo` / `--kib N` | / 512 | Recorder protocol with CRC verification. |
| `--request HEX`, `--second HEX` | | Raw `MsgSend` messages for a NAME, 1–1024 bytes. `--second` enables the sweep. Status must be 0. |
| `--read N`, `--write N` | | For a PATH: bytes per request, up to 1 MiB. Writes go to offset 0. The second caller has its own descriptor. |
| `--budget US` | 1000 | Longest acceptable probe wait. |
| `--probe P`, `--first P` | 30, 31 | FIFO priorities, 1–63. |
| `--range LO:HI` | 28:32 | Second-caller priorities. `0:0` turns the sweep off. |
| `--trials N` | 10 | Trials per row. |
| `--delay US` | 0 | Extra time between the reply and the probe release. |
| `--cpu N`, `--caller-cpu N` | 0, 1 | Probe CPU (must be the service's) and caller CPU. |
| `--settle MS` | 10 | Pause between non-demo trials. |
| `--no-threads` | | Skip `/proc` inspection. Causes become `unknown`. |
| `--json PATH` | | Save every trial. |

## The capture format (version 2)

The header records the target, operation, PIDs, every setting and `threads`, which says whether `/proc` was readable. `columns` names the fields of each entry in `samples`. All times are in nanoseconds.

| Column | Meaning |
| --- | --- |
| `priority`, `trial` | Second caller's priority (0 = none) and trial number. |
| `reply_ns`, `second_ns` | First and second request durations. |
| `probe_ns`, `gap_ns` | Probe wait, and the time from the reply to the probe release. |
| `crc32`, `collected_ns` | Verified CRC (demo), and the time from the request to collecting it. |
| `tid`, `prio`, `real`, `state`, `cpu` | The busy service thread from the snapshot. |
| `receiving`, `elsewhere` | Threads in `MsgReceive`; whether a service thread was busy on another CPU. |

The trailer has `rows` with `{priority, late, unclear, cause}`, the totals and `exit`. `scripts/yoin.py validate` recomputes all of it from the samples, including every CRC and the guest's real exit code in the `.exit` file next to the capture. It rejects any capture that disagrees.

## Limits

- **VM timing.** All numbers come from QNX 8.0.0 on two vCPUs under QEMU/KVM on a laptop. They show a scheduling interaction, not the worst case of a physical ECU. Absolute values shift with host load; across our runs the reply speed-up ranged from 36× to 48×. The pattern of late cells did not change.
- **One CPU, one moment.** The probe watches one CPU, starting at one instant after the reply. Interference that starts later, or a service that moves between CPUs without being pinned, is outside what a trial sees. The `elsewhere` rule turns the second case into `unclear` rather than OK.
- **Your priorities.** The budget, probe priority and caller priority are inputs. Yoin answers "would a task at P wait longer than B?", and you choose P and B.
- **Snapshot, not trace.** The cause comes from one snapshot per trial, so it names the thread and priority, not the code it was running. For a full timeline, use the QNX kernel trace (`tracelogger`) or Momentics System Profiler. Yoin tells you whether to look, and where.
- **Repeatable requests.** Raw and path modes send the same request many times, and `--write` writes real data. Use a test instance. Requests that need a session or changing content need an adapter. The demo protocol is one example.
- **Privileges.** Reading another process's `/proc` entry and using priorities above 63 need the right abilities. In the test image Yoin runs as root.
