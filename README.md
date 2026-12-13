# After the Reply

**The reply got 34× faster. Another thread waited 3.86 ms.**

After the Reply is a QNX 8.0 command-line checker for the cost of work that happens after a service answers. It sends a request to a named service, wakes a probe thread on the service CPU and measures how long the probe takes to run. Then it repeats the test with a second caller at different priorities.

An engineer reviewing a performance change can test the existing service binary from a separate process. The checker owns the clocks, the probe, the workload and the verdict.

## See the result

With Python 3.10+ and Make, run `make report` and open `build/report.html` locally. This validates the [captured QNX measurements](docs/evidence/) and builds a self-contained interactive report. Select **Reset priority** at 29, then 30.

```text
After the Reply  |  QNX 8.0  |  Probe P30  |  1000 us budget
First pair: medians without a second caller. Grid: late probes per 10 trials.
Service             Reply us   Probe us   none   28   29   30   31   32  Exit
reply-after-work      3881.7       79.7      0    0    0    0    0    0     0
reply-first            114.7     3860.1     10   10   10   10   10   10     1
reset                   95.8       29.9      0    0    0   10   10   10     1
worker                  82.3       28.1      0    0    0    0    0    0     0
240 independently checked CRCs
```

Every job computes a CRC-32 over 512 KiB. Moving the calculation after the acknowledgment cut the one-caller median reply from 3.882 ms to 0.115 ms. Meanwhile the probe's median wait rose from 0.080 ms to 3.860 ms. All checksums matched. [Guest console output](docs/evidence/console.txt) · [How the timing works](docs/METHOD.md)

## Run it on QNX

Tested with QNX SDP 8.0.6, `qcc -Vgcc_ntox86_64`, QNX OS 8.0.0 in x86_64 QEMU 8.2.2 with KVM on Ubuntu 24.04 under WSL2. Use a Linux host with Bash, Python 3.10+, Make, QEMU x86_64, writable `/dev/kvm` and an installed, licensed [QNX SDP 8.0](https://qnx.software/en/developers/get-started/qnx-everywhere) including x86_64 and `mkqnximage`.

From the checkout root in Bash, run

```bash
source ~/qnx800/qnxsdp-env.sh
qcc -V
make
make demo
```

`make` builds `build/x86_64/afterreply` and `build/x86_64/crc-service`. The demo builds the image, boots QEMU, runs all four services and saves serial output, JSON and actual guest exit codes in a fresh `build/run.*` directory. It prints the comparison and updates `build/report.html`. Use `make report` to return to the published capture.

The VM scripts use a dedicated directory at `~/afterreply-vm`. To choose a different empty directory, export `QNX_VM_DIR` before running the scripts. The disk runs in snapshot mode. The serial console needs no SSH or host bridge.

## Check a service yourself

Start an interactive guest from the host.

```bash
./scripts/vm-create.sh
./scripts/vm-run.sh
```

Wait for **Startup complete** and press Enter. In the guest, start the included service, wait for its ready message and run the checker.

```sh
crc-service audit --reset &
afterreply audit --demo --tid 1 --range 28:32 --budget 1000 --json /tmp/audit.json
echo $?
```

The `service` column shows the priority sampled on thread 1 before and after starting the second caller. The verdict covers the probe wait only. The table shows medians, and **any** probe wait above budget counts. Press Ctrl+A then X to exit QEMU.

| Checker exit | Meaning |
| --- | --- |
| 0 | All probe waits within budget |
| 1 | One or more probe waits exceeded budget |
| 2 | Input, IPC, scheduling, measurement or verification error |

For your own local `name_attach` service, pass valid repeatable request bytes in wire order using `--request HEX`. Add `--second HEX` to sweep priorities. Choose a test instance, point `--cpu` at the service's CPU and use a different `--caller-cpu`. Raw mode expects status zero and measures timing. The service controls its own protocol and thread placement. [Check the unmodified QNX SDK server](docs/CODELAB.md#5-check-an-existing-binary) · [All options and JSON format](docs/METHOD.md)

## Why the second caller matters

QNX can lend the caller's priority to a server. [MsgReply](https://www.qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.lib_ref/topic/m/msgreply.html) leaves that priority in place. Resetting it helps until a new caller finds the server busy and the kernel applies [server boost](https://qnx.com/developers/docs/8.0/com.qnx.doc.neutrino.sys_arch/topic/ipc_Server_boost.html). The checker generates that arrival on purpose. A separate worker lets the receiving thread handle the next message while the calculation continues at priority 10.

## Reproduce and verify

Run `make test` with the SDP environment loaded. It checks the saved evidence, boots a new guest, compares all four strategies and drives the unchanged `name_attach` sample from the installed QNX manual. The sample stays in the local build directory and test image. The demo runner accepts expected late results. Use the **checker** exit code for a CI decision on an individual service.

[Hands-on codelab](docs/CODELAB.md) · [Measurement notes](docs/METHOD.md) · [QNX evidence](docs/SUBMISSION.md) · [MIT licence](LICENSE)
