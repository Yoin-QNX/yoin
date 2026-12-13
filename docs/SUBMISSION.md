# After the Reply

**The reply got 34× faster. Another thread waited 3.86 ms.**

Category — Developer Tooling & Host Tools

Bonus entries — Best Codelab/Tutorial and Best Use of QNX-specific Technologies

## Inspiration

Suppose a recording service spends a few milliseconds on a checksum. A developer moves the work after the acknowledgment. The caller sees a faster response and every checksum still passes. What happens to a control task sharing the CPU?

## What it does

After the Reply tests a running QNX service from a separate process. It times a request, releases a probe thread on the service CPU, and measures how long that thread waits to run. It then introduces a second caller and changes its priority one step at a time.

The developer chooses a time budget. A single late wake-up produces a failing exit code. The terminal shows the priority where the problem appears. The JSON preserves every trial. The interactive report lets a reviewer compare four implementations and inspect the priority readings behind each result.

## Why QNX

A QNX service can inherit the caller's priority when it receives a message and keep it after replying. A second caller can boost a busy server even after the server explicitly lowers its priority. We use QNX message passing to create both conditions, run masks to put the probe beside the service, and FIFO scheduling to expose the effect of equal priority.

The checker supplies the timing instrumentation. To test a compatible existing binary, give it the local service name and repeatable request bytes. We used this interface against the unchanged server from the QNX SDK's `name_attach` manual.

## What we learned

We ran QNX OS 8.0.0 on two x86_64 QEMU/KVM CPUs. With one caller, moving a 512 KiB CRC calculation after the reply cut median acknowledgment time from 3.882 ms to 0.115 ms. The probe's median wait rose from 0.080 ms to 3.860 ms.

Across six conditions, replying first exceeded our 1 ms budget in 60 of 60 trials. Resetting the receiver's priority to 10 looked successful with one caller. A second caller at 29 produced zero misses in ten trials. At 30 it produced ten. Moving the calculation to a separate worker kept all 60 probe waits within budget. All 240 checksums matched on QNX and on the host.

The hardest part was separating the measurement from the server. The checker has its own clocks and threads. It records the actual time gap after the reply and retrieves the checksum only after the probe wakes. Changing the probe priority from 30 to 32 moved the first late row with it in a follow-up test.

## Try it

Run `make report` to inspect the saved measurements. With the SDP environment loaded, `make demo` runs the four implementations in QEMU. The [codelab](CODELAB.md) walks through the experiment. `make test` also moves the probe priority and checks the SDK server. The [method](METHOD.md) explains how to choose a budget and interpret VM timings.

## Evidence for reviewers

| File | What to inspect |
| --- | --- |
| [Makefile](../Makefile) | C11 builds with QNX SDP 8.0.6 and `qcc -Vgcc_ntox86_64` |
| [vm-create.sh](../scripts/vm-create.sh) and [vm-run.sh](../scripts/vm-run.sh) | `mkqnximage` recipe, target executables and two-CPU QEMU/KVM boot |
| [common.h](../src/common.h) | `schedule_on()` applies `ThreadCtl(_NTO_TCTL_RUNMASK)`, sets FIFO scheduling and queries `SchedGet` |
| [afterreply.c](../src/afterreply.c) | `main()` uses `name_open` and `ConnectServerInfo`. `measure()`, `send_request()`, `next_caller()` and `observer()` coordinate timed `MsgSend` calls and the probe. `snapshot()` reads the remote thread priority. `reference()` checks the CRC and `row()` counts late trials |
| [service.c](../src/service.c) and [protocol.h](../src/protocol.h) | `main()` uses `name_attach`, `MsgReceive` and `MsgReply` for the four strategies. `calculate()` does identical work in each. `worker()` runs it on a separate thread |
| [sdk-sample.sh](../scripts/sdk-sample.sh) and [demo.sh](../scripts/demo.sh) | Local SDK sample build and serial commands for the guest, including the raw request test |
| [report.py](../scripts/report.py) | `validate()` verifies trial order, timing, PID separation, CRCs and verdicts. `load()` compares the actual guest exit status |
| [Target](evidence/target.txt), [console](evidence/console.txt) and [JSON](evidence/) | QNX version, processor count, process IDs, measured results and checker exits |
