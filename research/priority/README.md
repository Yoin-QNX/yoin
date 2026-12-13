# The reply was fast. Who had to wait?

**Research decision, December 13, 2026.** Prioritize a QNX test that finds the smallest change in caller priority or arrival order that makes another task late. The intended user is an engineer reviewing a performance patch to a QNX service. A coding agent can use the same failed case to guide a repair. The experiment here tests hand-written alternatives in a controlled program. It has yet to evaluate an independently submitted patch.

## The concrete failure

A service accepts a request, acknowledges it and finishes some calculation. The caller can now continue. On QNX the server can keep running at the caller's priority after the reply. Lowering its priority helps. Then a second client arrives while the server is busy. If no thread is waiting to receive the next request, QNX can raise the server's priority again to help it clear the queue. The server's unfinished calculation now gets CPU time ahead of a different task.

In this experiment the service runs at 10, the first caller at 31 and the waiting test thread at 30. We change only the second caller's priority between the two middle rows. The test budget for the waiting thread is 1 ms. Numbers are medians in milliseconds across two blocks of 25 trials per case.

| Strategy | Next caller | First reply | Second reply | Other thread wait | Over budget | Calculation finished from first send |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Reset to 10 | None | 0.057 | — | 0.026 | 0/50 | 4.097 |
| Reset to 10 | 29 | 0.063 | 3.982 | 0.026 | 0/50 | 4.014 |
| Reset to 10 | 32 | 0.066 | 3.997 | 3.968 | 50/50 | 4.082 |
| Separate worker at 10 | 32 | 0.017 | 0.057 | 0.030 | 0/50 | 5.014 |

The ordinary second caller also waited roughly 4 ms. Raising its priority changed who else had to wait. In all 50 ordinary trials the calculation thread's sampled priority was 29. In all 50 urgent trials it was 32. The reset itself had succeeded in both groups. A dedicated worker protected both replies and the test thread in this setup. Its work finished about 0.93 ms later at the median. A product must check that cost against the application's own completion requirement.

There is a simpler single-caller case. Doing the calculation before replying gave a 3.995 ms median reply. Moving it after the reply cut that to 0.062 ms and the waiting thread's median delay rose from 0.063 to 3.916 ms. Changing just the caller from priority 29 to 30 moved this second delay from 0.026 to 3.919 ms. At equal FIFO priority the running calculation kept the CPU. The waiting thread is deliberately released after the reply, so this comparison measures responsiveness after acknowledgment. Its release occurs at different absolute times across those two implementations.

## Why this problem merits a test

- The [QNX 8 guide to message priority inheritance](https://qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.getting_started/topic/s1_msg_Priority_inheritance_trick.html) explicitly discusses resetting priority before doing more work. The [MsgReply reference](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreply.html) and [server boost documentation](https://qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.sys_arch/topic/ipc_Server_boost.html) explain the two separate mechanisms. This is expected scheduling behavior.
- [Becker and colleagues, RTAS 2023](https://www.iris.sssup.it/handle/11382/559313) study predictability in QNX synchronous IPC. An [OpenQNX design discussion](https://forums.openqnx.com/t/topic/3768) describes a developer trying to preserve timely heartbeats during bursts of work. Those are relevant problems. Neither source measures prevalence of this particular pattern in current products.
- [QNX's porting team](https://qnx.software/en/blog/2026/porting-to-qnx-with-ai-coding-agents) describes requiring executable evidence from coding agents. The useful feedback here would be a replayable sequence of two calls and an independent timing measurement. No data here establish how often agents introduce this error.

## What already exists

The comparison is based on published descriptions. No competitor code was benchmarked.

| Direction | Closest precedent | Decision |
| --- | --- | --- |
| Trace reports, CI budgets and inversion detection | [Deadline CI](https://devpost.com/software/deadline-ci), [qgate](https://devpost.com/software/qgate-bfpqlc), [KEVIN](https://devpost.com/software/kevin-kernel-event-interpreter) | Very crowded. A test that generates the triggering workload could feed these tools. |
| Client/server scheduling benchmark | [ChronoQNX](https://devpost.com/software/chronoqnx-deterministic-ipc-scheduling-jitter-profiler), [Scheduloscope](https://github.com/fetachino/qnx-scheduloscope) | Closest overlap. Generating constrained two-call counterexamples against another team's server would distinguish the project. |
| Server timeouts and fault injection | [Faultline's unblock tutorial](https://zuhairhalawa.github.io/faultline/qnx-timertimeout-unblock/), [FaultLab](https://devpost.com/software/faultlab-gulfe5) | Strong native QNX mechanisms, already well demonstrated. |
| Signal validation and playback | [QPP playback](https://github.com/qnx/qnx-posix-publish-subscribe/blob/main/playback/README.md), [VssWarden](https://devpost.com/software/qnx-vss-warden) | Keep a signal reader as a possible customer of the test. File and schema checks alone remain too portable. |

The scheduling phenomenon is documented. The product opportunity is automatically searching for and shrinking the smallest scenario that disproves a patch's timing claim. I found no identical workflow among these entries. There is no guarantee of novelty, adoption or prize outcome.

## How to inspect or reproduce it

Open the report generated from [forward](priority-forward.csv) and [reverse](priority-reverse.csv) runs. From the repository root, Python 3 alone suffices for this part.

```sh
python3 research/priority/report.py
```

Open `build/priority-report.html` and select **Ordinary request**, **Urgent request**, then **Separate worker**. The bars measure separate durations. They do not form one cumulative timeline.

To repeat on a Linux host with QNX SDP 8.0.6, QEMU x86_64 and KVM, run

```sh
. ~/qnx800/qnxsdp-env.sh
./scripts/priority-probe.sh
python3 research/priority/report.py build
```

The script creates a separate image under `build/priority-vm` and leaves the dashboard image untouched. It saves the serial log and both new CSVs in `build/`. Runs depend on host scheduling and CPU speed. The 1 ms threshold illustrates a timing budget chosen for the experiment. Use a real product requirement before making release decisions.

### Measurement details

- [probe.c](probe.c) uses native QNX channels, MsgSend, MsgReceive and MsgReply. ThreadCtl pins both callers to CPU 1. The server, optional worker and probe share CPU 0. All use SCHED_FIFO. SchedGet reads the effective priority. The caller checks each reply. Only one request with expensive work is outstanding at once.
- Each case uses 25 inputs. The first block executes all 12 cases and the next executes them in reverse order in the same VM. The 600 observations describe this fixture. They are correlated repetitions, not independent vehicles, field incidents or AI attempts.
- `reply_ns` and `second_ns` cover each MsgSend. A zero for the second means no second call. `after_priority` is sampled by the server after replying and after any explicit reset. `sampled_priority` is queried by the first client on the thread assigned the computation just before releasing the probe. It is a snapshot, not a trace of every instruction.
- In the two-caller cases the coordinator drops to 25 on CPU 1 before waking the second caller. The second sender preempts it. The coordinator samples priority, timestamps the release and posts the probe semaphore. `release_gap_ns` records time between the first return and probe release. `probe_ns` is elapsed time from just before that post to the probe reading the monotonic clock. It includes wake-up overhead and excludes the release gap. The observer has its own clock reading but shares the process with the server.
- `work_end_ns` is time from the first send to calculation completion. The [report generator](report.py) checks all 600 outputs against a separate implementation of the three-million-step calculation, validates case order and rejects missing trials. The work is synthetic. Timings describe a VM with two virtual CPUs. The test cannot certify a hardware deadline.

## What must work before committing to the entry

1. Exercise an independently built QNX service across a process boundary. Give the tester a client adapter, allowed priorities and an explicit latency budget. Keep the tester in charge of release events, timestamps and output validation.
2. Generate a failing request pair and shrink it. Prove which single change triggers the miss, repeat in both orders, and save the workload for another developer to run. Include a separate unchanged service as a negative control.
3. Give a coding agent only the service and a task. Record its first patch. Run held-out cases and return the failing replay. Recheck both responsiveness and completion of the original work on the repair. If the first patch succeeds, report that outcome.
4. If the result requires editing the test subject to reveal its own bug, keep this as a QNX scheduling codelab. A reusable verifier still needs independent evidence.
