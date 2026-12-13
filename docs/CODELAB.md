# Codelab: the reply was faster, so who paid for it?

**Time:** about 30 minutes. **You will need:**

- a Linux host with Bash, Make, Python 3.10+, QEMU x86_64 and a writable `/dev/kvm`;
- a licensed QNX SDP 8.0 with the x86_64 target, `mkqnximage` and the local documentation.

We used SDP 8.0.6.

Imagine an event recorder on a vehicle computer. A brake controller at priority 31 sends it each event. The recorder checksums the event and acknowledges it. A lane-keeping loop at priority 30 shares the recorder's CPU. A reviewer proposes acknowledging first and checksumming afterwards, so the brake controller waits less.

In this lab you will:

1. make that change and watch every latency number improve;
2. find out what it cost the lane-keeping loop;
3. try the fix the QNX documentation suggests and watch a second caller defeat it;
4. land a fix that holds;
5. turn the check into a build gate;
6. point the same tool at services you did not write.

## 1. Build and boot QNX

From the repository root:

```bash
source ~/qnx800/qnxsdp-env.sh
make
./scripts/vm-create.sh --test
./scripts/vm-run.sh
```

`make` cross-compiles two programs with `qcc`:

- `yoin`, the checker;
- `yoin-recorder`, the service you will change.

`vm-create.sh` builds a QNX 8.0 image with `mkqnximage`. The `--test` option also compiles the `name_attach` server from your local QNX manual, for step 6; leave it out if the manual is not installed. `vm-run.sh` boots two CPUs under KVM on the serial console.

Wait for **Startup complete**, press Enter and check:

```sh
uname -a
pidin info | head -3
```

You should see QNX 8.0.0, x86_64 and two processors. Everything up to step 5 runs in this guest.

**The layout.** The recorder runs on CPU 0 at base priority 10. `yoin` sends events at priority 31 from CPU 1, so its caller stands in for the brake controller. Its *probe* runs at priority 30 on CPU 0 and stands in for the lane-keeping loop. On QNX a larger number means higher priority. The budget is 1,000 µs: the longest the loop may wait for its CPU.

## 2. The baseline

```sh
yoin-recorder base --reply-after-work &
yoin base --demo --range 0:0
```

Read the `none` row:

- **reply us** is how long the brake controller waited for its acknowledgment. Expect about 4,000 µs, because the checksum runs first.
- **probe us** is how long the lane-keeping loop waited for CPU 0 after that acknowledgment. Expect under 100 µs.

The verdict is **OK**. Every checksum was verified against the checker's own calculation.

## 3. Make it faster

Before you run it, predict: which number falls, and does the other one move?

```sh
yoin-recorder fast --reply-first &
yoin fast --demo --range 0:0
echo $?
```

The reply drops to about 100 µs, roughly 40× faster, and every checksum still passes. But the probe now waits about 4,000 µs, and the exit status is 1. The `holder` column names the service thread that was in the way, and `cause` says why:

```text
Cause:  service thread 1 kept running at priority 31 after MsgReply, the
        priority of the request it had already answered. ...
```

When a QNX thread receives a message, it runs at the sender's priority. `MsgReply` does not undo that. So the checksum now runs at the brake controller's priority 31, above the loop's 30, although the brake controller stopped waiting long ago.

**Convince yourself.** If the priority really comes from the caller, raising the caller should raise the service thread too:

```sh
yoin fast --demo --range 0:0 --first 40 --trials 5
```

The holder is now `t1 P40`.

## 4. The documented fix, and how a second caller breaks it

The QNX Getting Started guide covers exactly this situation. It calls running at the client's priority after the work for that client is done "incorrect", and suggests lowering the priority after replying. The recorder's `--reset` strategy does that, dropping to 10 before the checksum.

```sh
yoin-recorder reset --reset &
yoin reset --demo
```

This run adds a **sweep**. Each row sends a second event right after the first reply, at the priority in the `next` column. Look at the result:

- with one caller, the reset works;
- with a second caller at 28 or 29, it still works;
- from 30 up, the rows are LATE again, with cause `boost`.

The second event arrived while the only service thread was busy checksumming, so no thread was waiting in `MsgReceive`. In that case QNX applies **server boost**: it raises a busy thread of that channel to the sender's priority, so that the request is not starved. The System Architecture guide calls a server that needs it "poorly designed".

**Convince yourself again.** If boost is the cause, the failing rows depend on the probe's priority. Move the probe to 32:

```sh
yoin reset --demo --probe 32
```

Now only the second caller at 32 is late.

## 5. A fix that holds

The `--worker` strategy acknowledges at once, posts the job to a separate worker thread at priority 10, and goes straight back to `MsgReceive`.

```sh
yoin-recorder worker --worker &
yoin worker --demo
echo $?
```

The reply is fast and every probe is on time at every second-caller priority. The receiving thread is always free, so a second event never boosts the worker, and the worker's priority is one you chose.

Press Ctrl+A, then X, to leave QEMU.

## 6. Make it a gate

In code review you would compare two builds, not read tables. On the host, compare two saved captures:

```bash
python3 scripts/yoin.py compare docs/evidence/reply-after-work.json docs/evidence/reply-first.json
echo $?
```

It prints `REGRESSION` with the speed-up, the new probe wait and the rows that became late, and exits 1. Comparing against `worker.json` exits 0. Add `--markdown` for a table you can paste into a pull request.

To test two builds in a fresh QNX guest in one command:

```bash
python3 scripts/run.py gate --before "yoin-recorder rec --reply-after-work" \
    --after "yoin-recorder rec --reply-first" -- rec --demo
```

On a self-hosted CI runner with the SDP installed, that command fails the job when a change adds late probes.

## 7. Services you did not write

`yoin` needs no access to a service's code. Boot the guest again (`./scripts/vm-run.sh`) and try a resource manager by path:

```sh
yoin /dev/null --write 65536 --trials 5
yoin /dev/urandom --read 4096 --trials 5
```

This is the manual's own `name_attach` server, unmodified. Its messages are a 4-byte header followed by an integer:

```sh
on -C 0 sdk-sample -s &
yoin myname --request 040200002a000000 --second 040200002b000000 --trials 5
```

All of these pass. A tool that only ever says LATE would be useless, so these runs matter as much as the failures. `make test` runs nine such services, including QNX's open-source QPP publish/subscribe service, and expects every one to pass.

To check your own service:

1. run a test instance pinned to CPU 0 (`on -C 0 my_service &`);
2. give `yoin` its name and a request it can repeat safely, or its path with `--read` or `--write`;
3. set `--probe` and `--budget` to the priority and deadline of the work you are protecting.

## What you learned

- A faster reply can make the system slower for someone else, and no latency test of the service will show it.
- On QNX, post-reply work runs at the caller's priority unless you change it, and the obvious change is undone by server boost when nobody is receiving.
- Keep a thread receiving and give background work a priority you chose.
- Yoin measures this from outside the service, names the cause from `/proc`, and can block a build on it.

[Method and limits](METHOD.md) · [Back to the README](../README.md)
