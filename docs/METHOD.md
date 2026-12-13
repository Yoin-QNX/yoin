# What the checker measures

## Timeline of one trial

1. The checker opens a local service with `name_open` and verifies the server PID through `ConnectServerInfo`. Its observer and optional second caller are separate threads in the checker process. The service has no access to their semaphores. Each channel connection is reused for the sweep.
2. On CPU 1, the first caller times a synchronous `MsgSend` at priority 31. A zero-status response ends that timer. In the CRC protocol a job reply acknowledges acceptance. It need not mean completion.
3. The caller waits at least 200 µs on its own CPU. With `--tid`, it queries the nominated thread's effective priority using `SchedGet`. For a two-caller trial it drops to priority 1 and releases the second sender on CPU 1. That sender preempts it until blocking or completing the call. The checker takes another optional priority snapshot.
4. The checker reads `CLOCK_MONOTONIC`, posts the probe semaphore and waits. The probe reads the same clock as soon as it wakes on CPU 0. Their difference includes semaphore and scheduling overhead. This is a controlled release after acknowledgment. It measures responsiveness at that instant. The release time relative to the original request differs across implementations.
5. The checker waits for both observations before collecting the CRC. A table-based implementation checks the service's bitwise CRC. The host independently reconstructs every input and verifies the saved CRC with Python's zlib. Only one CRC job is outstanding. The second request is a short ping.

The server, worker and probe share CPU 0. The server and worker start at 10 and the probe runs at 30. The threads use FIFO scheduling. At equal priority, a ready probe normally waits until the running computation blocks or yields. The main service thread's priority is distinct from the worker's. A priority snapshot alone cannot establish what a thread was executing or whether it was blocked.

## Four strategies

| Command argument | When the CRC runs | Expected observation |
| --- | --- | --- |
| `--reply-after-work` | Before MsgReply | Slow acknowledgment, prompt probe |
| `--reply-first` | After MsgReply on the receiving thread | Fast acknowledgment, probe delayed by retained priority |
| `--reset` | After MsgReply and an explicit reset to priority 10 | A waiting second caller can raise the server priority again |
| `--worker` | Separate FIFO thread at 10 | Receiving thread can handle a ping while the calculation continues |

QNX documents [post-reply priority](https://qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.getting_started/topic/s1_msg_Priority_inheritance_trick.html) and [server boost](https://qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.sys_arch/topic/ipc_Server_boost.html). Both are expected behavior. Different run masks, thread pools, priorities, workloads, arrival times and channel flags can change the result.

## Options

Run `afterreply --help` on QNX. The service name is relative to `/dev/name/local`.

| Option | Default | Meaning |
| --- | --- | --- |
| `--demo` | Explicit | Use the bundled CRC protocol, including ping and result check |
| `--request HEX` | Explicit | First raw message, 1–1024 bytes as hex pairs, no spaces |
| `--second HEX` | None in raw mode | Add the second message and priority sweep |
| `--first P`, `--probe P` | 31, 30 | FIFO priorities from 1 through 63 |
| `--range LO:HI` | 28:32 | Inclusive second priorities from 2 through 63. The first row always has one caller |
| `--budget US` | 1000 | Maximum probe wait in microseconds, inclusive |
| `--trials N` | 10 | 1–1000 repetitions per row |
| `--delay US` | 200 | Minimum time between first return and setting up the second request or probe |
| `--settle MS` | 10 | Pause at the end of each raw trial |
| `--cpu N`, `--caller-cpu N` | 0, 1 | Distinct CPU indices. The checker pins its own threads via ThreadCtl |
| `--tid ID` | Off | Sample one service thread's effective priority twice. Mixed readings show as mixed |
| `--json PATH` | Off | Write a versioned JSON capture. The console remains readable |

Raw mode uses an opaque reply buffer of 1024 bytes and requires status zero. It checks no application payload. Use requests appropriate to an isolated test service, since the checker sends them repeatedly. Use a service-specific adapter for transactions requiring session state or dynamic message construction. A 30-second process alarm guards a stalled connection or trial. Choose the service thread explicitly if sampling priority. The checker needs scheduler access to that thread. A failed check is different from a timing violation.

## Reading a capture

`columns` gives the order for each array in `samples`. Priorities, trial counts, CPU choices, probe budget, service name, process IDs, late count and exit code are recorded at the top level. Array timestamps are elapsed nanoseconds.

| Column | Interpretation |
| --- | --- |
| priority, trial | Second caller priority, zero for none. Trials start at zero per row |
| reply_ns, second_ns | First and second MsgSend durations. Second is zero for a single caller |
| probe_ns | From just before semaphore release to the probe reading the clock |
| gap_ns | From shortly after the first return to just before the release |
| crc32 | Checked unsigned CRC in demo mode |
| before, after | Two external priority readings around the optional second caller. Zero when disabled |
| collected_ns | First submission through retrieval of the result, including probe and ping waits. This gives an upper bound on completion time |

The illustrative 1 ms budget was chosen for this experiment. Absolute times vary with host load, KVM and CPU frequency. A VM run can reveal a scheduling interaction but cannot establish a physical device's worst-case timing. The saved comparison uses medians of ten trials per cell from one VM session, with every over-budget trial counted. `make test` checks the expected median pattern for this workload. The target checker flags even a single overrun.
