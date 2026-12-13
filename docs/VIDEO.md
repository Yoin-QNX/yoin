# Video script (2 min 40 s)

Record at 1920×1080. Use a terminal at 18 pt or larger, and `build/report.html` in a browser at 110% zoom. Every number on screen must come from `docs/evidence` or a live run; do not retype any. Show the guest's `uname -a` once, so viewers can see it is QNX.

| Time | Screen | Voice |
| --- | --- | --- |
| 0:00–0:10 | Report hero: **"The reply got 37× faster. Another task waited 4.1 ms."** The two stat cards. | "We made a QNX service reply thirty-seven times faster. Every test passed. And a task that never talked to it now waits four milliseconds for its CPU." |
| 0:10–0:25 | Timeline, *Reply, then work*. Hover the striped bar. | "This recorder now acknowledges first and checksums afterwards. On QNX, a thread that receives a message takes the sender's priority, and replying doesn't give it back. So the checksum runs at priority thirty-one, above our priority-thirty task." |
| 0:25–0:35 | Title card: **Yoin**, *detect the hidden real-time cost of faster QNX services*. | "Yoin measures that cost from outside the service." |
| 0:35–1:05 | QEMU terminal: `uname -a`, then `yoin-recorder fast --reply-first &` and `yoin fast --demo --range 0:0`. The table appears; the Cause and Fix text. `echo $?` prints 1. | "Here it is on QNX 8. Yoin sends the request, then the moment the reply returns it releases a probe on the service's CPU and times it. While it waits, Yoin reads the service's threads from slash-proc. Thread one, still at priority thirty-one: inherited. Exit code one." |
| 1:05–1:35 | Report grid. Select *Reply, reset priority, work* at P29 (green), then P30 (red, `B`). | "The QNX guide's fix is to lower the priority after replying. It works, until a second request arrives while the thread is busy. Then the kernel applies server boost and lifts it right back. Yoin sweeps that second caller across priorities and finds the exact line." |
| 1:35–1:50 | The "Checks" section. | "We test the diagnosis itself. Raise the caller to forty, and the thread follows it to forty. Move the probe to thirty-two, and the failing rows move with it." |
| 1:50–2:10 | Grid row *Reply, hand to a worker*, all green. Then the terminal: `run.py gate … --after reply-first` prints REGRESSION, exit 1. | "The fix that holds: keep a thread receiving and give the work its own priority. And because this is a build question, Yoin compares two builds in QEMU and fails the one that regresses." |
| 2:10–2:30 | The "Unmodified services" table. | "A checker that always says late is useless. Nine services we didn't write, including procnto, the QNX6 driver and QNX's own publish-subscribe service, all pass. No false alarms." |
| 2:30–2:40 | README hero and the repository URL. | "Yoin. A faster reply shouldn't cost someone else their deadline. The codelab takes thirty minutes." |

**Do not say** that Yoin found a bug in QNX or in any shipped service. The regressions are ours, written to match the documentation.
