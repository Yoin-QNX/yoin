# Yoin: Devpost text

**Tagline:** Detect the hidden real-time cost of faster QNX services.

**Category:** Developer Tooling & Host Tools. **Also entering:** Best Use of QNX-specific Technologies, Best Codelab/Tutorial.

## Inspiration

**The reply got 37× faster. Another task waited 4.1 ms.**

A recorder service on QNX acknowledged each event, then checksummed it: a classic latency win. The reply fell from 4.18 ms to 0.11 ms and every checksum still passed. A task at priority 30 on the same CPU, though, went from waiting 0.08 ms to 4.09 ms, in 60 of 60 trials.

On QNX, a thread that receives a message runs at the sender's priority, and `MsgReply` does not give it back. Work done after replying runs at the priority of a caller who is no longer waiting. The documented fix, lowering the priority after replying, is undone by *server boost* whenever the next request arrives while no thread is receiving. Neither effect appears in the service's timing or in its caller's. It appears as a delay for *someone else*, and nothing in a normal review looks there.

*Yoin* (余韻) is the resonance that lingers after a bell stops.

## What it does

`yoin` runs on the QNX target and tests a running service from outside, without changing its code.

- **Measures.** It sends a request at priority 31 from one CPU. At the moment the reply returns, it releases a probe thread at priority 30 on the service's CPU and times how long the probe waits to run. Then it repeats with a second caller at each priority from 28 to 32.
- **Diagnoses.** While the probe waits, it reads the service's threads from `/proc/<pid>/ctl`. It names the cause: priority kept after `MsgReply`, server boost, raised, or the thread's own priority. It also prints the fix.
- **Fails.** Exit 1 if any probe waited longer than the budget, 3 if the measurement could not tell.
- **Works with real interfaces.** It reaches `name_attach` services by name with raw request bytes, and resource managers by path with `read` or `write`.

On the host:

- `yoin.py validate` recomputes every verdict, CRC and exit code from the raw trials.
- `yoin.py compare` fails when a new build adds late probes, and writes a Markdown table for the pull request.
- `run.py gate` boots QNX in QEMU and compares two builds in one command.
- A single-file interactive report shows where the time went, the full priority sweep, the diagnosis checks and the clean controls.

## How we built it

- **Languages and SDK:** C11 with QNX SDP 8.0.6 (`qcc -Vgcc_ntox86_64`), and Python's standard library on the host.
- **Target:** QNX OS 8.0.0 images built with `mkqnximage`, booted on two x86_64 vCPUs under QEMU/KVM, driven over the serial console. No SSH or networking is needed.
- **QNX APIs:**
  - `MsgSend`, `MsgReceive` and `MsgReply`;
  - `name_attach` and `name_open`;
  - `ConnectServerInfo`, to find the server behind a connection or file descriptor;
  - `ThreadCtl(_NTO_TCTL_RUNMASK)`, `SCHED_FIFO` and `SchedGet`;
  - `devctl(DCMD_PROC_TIDSTATUS)` on `/proc`, reading each thread's `priority`, `real_priority`, state and `last_cpu`.

The demo service, `yoin-recorder`, implements four strategies with identical work: reply after work, reply first, reply then reset the priority, and reply then hand the job to a worker. The second and third are **deliberate regressions** that follow situations the QNX documentation describes. They are not bugs we found in other people's code.

## Challenges

**Measuring something that happens after the measurement ends.** We audited our own checker and fixed three flaws, each now covered by a regression test:

- **The release delay.** It released the probe 200 µs after the reply. With 1.1 ms of post-reply work, that let a late service pass. The release is now immediate. A trial counts as OK only if the release gap plus the probe wait is within budget, which is a provable bound for any task that became ready at the reply.
- **The priority drop.** To let the second caller go first, it dropped to priority 1. The serial console driver then delayed the probe release by up to 1.6 ms. It now steps only just below the second caller.
- **`real_priority`.** On QNX 8.0 it reports the inherited priority, not the original base priority, so our first diagnosis mislabelled inheritance. We now check the diagnosis by experiment. With the caller at 40, the busy thread follows it to 40. With the probe moved from 30 to 32, the boosted rows move with it.

## Accomplishments

- One run of 240 trials on QNX shows the regression, the documented fix failing under server boost, and a fix that holds. Every checksum is verified on QNX and again on the host.
- There were no false positives on nine unmodified services: procnto (`/dev/null`, `/dev/zero`, shared memory), `random`, `devb-eide` with QNX6, a FIFO, `devc-pty`, the QNX manual's `name_attach` server, and QNX's open-source QPP publish/subscribe service.
- The build gate works end to end in QEMU. A reply-first build fails it and the worker build passes.

## What we learned

A latency improvement can be a real-time regression. On QNX, "who is waiting for this work?" and "at what priority does this work run?" are separate questions, and message passing ties them together until you separate them deliberately.

## What's next

- **A `--fixed` diagnosis** for channels created with `_NTO_CHF_FIXED_PRIORITY`.
- **Adaptive partitioning budgets** as an alternative probe.
- **Captures from physical boards.** All our numbers come from a VM, so they show the scheduling interaction but not a board's worst case.

## How Yoin differs from other QNX timing tools

Trace analysers explain a timeline you already recorded. Schedulability tools check a model. Latency harnesses time the caller. Yoin asks a narrower question that none of them ask directly: after this service replies, what does it cost a task it never talked to? It answers from a separate process, without a trace or a model. It then says which service thread was in the way and which QNX rule put it there.

## Try it

- `make report` validates the saved captures and builds the report. It needs no QNX.
- With the SDP loaded, `make test` boots QNX and runs everything above in about a minute.
- The [codelab](CODELAB.md) walks through it in 30 minutes.

## Evidence for judges

| File | What it shows |
| --- | --- |
| [src/yoin.c](../src/yoin.c) | The checker. `measure()` runs one trial; `inspect()` reads `/proc`; `classify()` names the cause; `row()` decides the verdict. |
| [src/recorder.c](../src/recorder.c) | The four strategies, with identical work. |
| [scripts/yoin.py](../scripts/yoin.py) | Host-side validation, `compare` and the report. |
| [scripts/run.py](../scripts/run.py), [session.py](../scripts/session.py) | The QEMU serial driver, the test suite and the gate. |
| [docs/evidence](evidence/) | Raw JSON, guest exit codes, the console log and the target's `pidin info` from the published run. |
| [tests/test_yoin.py](../tests/test_yoin.py) | Host tests for tampering, cause rules, timing errors and increased misses at any priority. |
