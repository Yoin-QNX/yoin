# The reply was fast. Who had to wait?

Imagine that a recording service acknowledges each block of data and calculates a checksum. A reviewer suggests sending the acknowledgment immediately. The caller will spend less time waiting. Will a different thread on the same CPU also run sooner?

In this lab you will make that change, measure its effect on a separate thread, and see why a second caller can defeat a promising fix. You will finish by testing a server from the QNX manual without changing its code.

## 1. Build the guest

Use a Linux host with Bash, Make, Python 3.10+, x86_64 QEMU, writable `/dev/kvm` and a licensed QNX SDP 8.0 with x86_64 tools, `mkqnximage` and the local C Library Reference. We used SDP 8.0.6. From the repository root in Bash, run

```bash
source ~/qnx800/qnxsdp-env.sh
make
./scripts/vm-create.sh --test
./scripts/vm-run.sh
```

The test image includes the SDK server for step 5. If the local manual is missing, omit `--test` and do steps 1–4. Wait for **Startup complete**, press Enter and run `uname -a`. Look for QNX 8.0.0 and x86_64. All commands through step 5 run inside this guest.

The two client threads run on CPU 1. The service and an independent probe share CPU 0. Higher numbers mean higher priority. The first client runs at 31. The probe runs at 30 and gets 1,000 microseconds to wake up once released. The checker releases it shortly after the first reply.

## 2. Change when the reply happens

Start the baseline. Wait for **Ready** after each command ending in `&` before starting the checker.

```sh
crc-service baseline --reply-after-work &
afterreply baseline --demo --tid 1
echo $?
```

Read the **none** row first. It has a single caller. **reply us** measures how long the request took to return. **probe us** measures how long the newly released thread waited. Record both medians. The checker and service PIDs should differ.

Now predict which number will fall and which will rise when the same thread acknowledges the job first.

```sh
crc-service early --reply-first &
afterreply early --demo --tid 1
echo $?
```

In the [saved run](evidence/console.txt), the median reply fell from 3,882 to 115 µs. The probe wait rose from 80 to 3,860 µs. The checker returned 1, and all checksums matched.

Look at **service** in the second run. The two readings of thread 1 show `31>31` with a single caller. QNX lends the receiving thread the caller's priority. Returning from `MsgReply` leaves the thread at that priority. While it calculates the checksum at 31, the probe at 30 has to wait.

## 3. Try lowering the priority

The next version resets the service thread to 10 immediately after replying. Predict whether the probe will run promptly with a single caller. Then consider a second caller arriving at priority 30.

```sh
crc-service audit --reset &
afterreply audit --demo --tid 1 --range 28:32 --budget 1000 --json /tmp/audit.json
echo $?
```

Compare the **29** and **30** rows. In our run the service went from 10 to 29, then from 10 to 30 in the next row. The probe went from zero misses to ten. When a new message arrives and no thread is waiting to receive it, QNX can boost the busy server. At equal FIFO priority, the running calculation can keep the CPU ahead of the newly ready probe.

**Test the explanation.** Leave the service untouched. If the probe has priority 32, where should the first late row be?

```sh
afterreply audit --demo --tid 1 --probe 32 --range 28:32
```

In our QEMU run only row 32 exceeded the budget. Look at **next us** at 31. The probe can now run promptly while the second caller still waits for the checksum. Raising the probe's priority solves only one of those waits.

## 4. Give the calculation to a worker

```sh
crc-service separate --worker &
afterreply separate --demo --tid 1
echo $?
```

The receiving thread can now answer the next message while a different thread calculates at priority 10. Compare **next us**, **probe us** and **misses** at 32 with the previous run. We saw zero misses in 60 trials. Check the last line for CRC verification. A fast acknowledgment still leaves work to finish.

Find the change in [service.c](../src/service.c). Follow `mode == WORKER` from the post to `pending` through `worker()` and the wait on `complete`. The checker retrieves the checksum after taking both timings.

## 5. Check an existing binary

The test image contains the server from the local QNX `name_attach` manual. [The build script](../scripts/sdk-sample.sh) compiles that program unchanged. It knows nothing about the probe or the CRC protocol.

```sh
on -C 0 sdk-sample -s >/tmp/sdk.log &
sleep 1
afterreply myname --request 040200002a000000 --trials 3
afterreply myname --request 040200002a000000 --second 040200002b000000 --trials 3 --range 29:31 --json /tmp/sdk.json
echo $?
```

The server registers as `myname`. On this x86_64 build, the first two bytes `04 02` encode the message type `_IO_MAX + 5` in little-endian order. Two padding bytes precede the 32-bit integer 42 or 43. The first command sends 42 three times. The second adds a call carrying 43 at each of three priorities, for 12 trials in total including the single-caller row.

Use repeatable messages from your own protocol on an isolated test instance. Raw mode requires a zero return status and leaves payload interpretation to you. Choose a CPU shared with the service and set the budget to match the task you care about. See [measurement notes](METHOD.md) for the full options.

## 6. Repeat the check

Press **Ctrl+A**, then **X** to leave QEMU. On the host, run

```bash
make test
```

This boots another guest, verifies every checksum, repeats the priority change and checks the SDK server. Open `build/report.html` and select the two neighboring reset cells at 29 and 30. Use `make report` to inspect the published capture instead.

For a regression check, use the individual guest command's exit code. Zero means all probe waits were within budget. One means at least one exceeded it. Two signals an error. The full tutorial test expects some deliberately late cases.

If the results differ, check the reported CPU count, the service thread priority and the recorded gap between reply and probe release. A short calculation may already be complete by the time the probe wakes. Compare several runs and retain every trial.
