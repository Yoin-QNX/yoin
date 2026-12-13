# SignalFit

Will your dashboard still read the driver’s door when the steering wheel moves to the other side?

A dashboard can read a perfectly valid signal and show the wrong answer. On a right-hand-drive car, the left front door belongs to the passenger. A type checker will happily accept that boolean.

SignalFit checks a reader’s signal paths, binary types and units against a QNX POSIX PubSub (QPP) catalog. A separate requirements file says which door the dashboard means. You supply the driver’s side for the vehicle being built. A passing check generates the bindings consumed by a read-only C11 client.

## See it in a minute

On a Linux host with Python 3.10+, Make, curl, sha256sum and a C11 compiler, run from the project root.

```sh
make demo
make test
make host
```

The first run downloads four public catalogs and checks their SHA-256 digests. Later runs reuse verified copies. Open **build/report.html** in a browser. The standalone report starts with the original reader and the right-hand-drive QPP profile. Select **Apply QPP fix**, then try both QPP profiles. **build/report.json** contains the checks, source hashes and CSV line numbers.

The two reader definitions are hand-written. The checker works the same way with a CSV supplied by a coding agent. It checks the declared reads and does not inspect arbitrary source code or estimate model error rates.

## Check a build

```sh
./signalfit.py readers/original.csv catalogs/qpp.json --driver right --intent readers/dashboard.json
```

The original reader exits with status 1. The two findings from the pinned QPP catalog are

```text
INTENT  Expected Vehicle/Cabin/Door/Row1/Right/IsOpen for driver_door.
TYPE  Reader expects int8 (1 byte). Source declares double (8 bytes).
```

The corrected [reader](readers/qpp.csv) uses `{driver}` for the door and `double` for the temperature. The left temperature setting stays on the left in both layouts.

```sh
./signalfit.py readers/qpp.csv catalogs/qpp.json --driver right --intent readers/dashboard.json --format json
```

For CI, run the checker directly. Exit 0 means every requested check matched, 1 means at least one mismatch or unverified read, and 2 means a usage or input error. With `--format header`, a failed check emits diagnostics to stderr and no C bindings. `make demo` compares passing and failing cases together.

See the [hands-on guide](docs/CODELAB.md) to add a signal, test a unit change and inspect the generated C inputs.

## QNX client

The [target capture](docs/evidence/target-info.txt) shows QNX OS 8.0.0 running in x86_64 QEMU 8.2.2 with KVM. We used QNX SDP 8.0.6 and qcc's default `12.2.0,gcc_ntox86_64` variant to build both binaries.

On Linux, install QNX SDP 8.0 with the x86_64 target and image tools, install `qemu-system-x86_64` and confirm your user can access `/dev/kvm`. From the project root run

```sh
. ~/qnx800/qnxsdp-env.sh
qcc -V
./scripts/vm-create.sh
./scripts/vm-run.sh
```

The first script runs `make all` and includes both programs in the system partition. Use a dedicated image directory, by default `~/qnx-vm`. To choose a different one, export `QNX_VM_DIR` before running both scripts. The second script boots a disposable disk snapshot with a serial console and isolated networking. Wait for `Startup complete`, press Enter and run these commands in the guest.

```sh
uname -a
pidin info
hello
echo $?
fl-reader
```

`hello` creates and destroys a private QNX IPC channel and exits with status 0 on success. Running `fl-reader` without arguments displays its usage. Press Ctrl+A, then X to exit QEMU. Run `make DRIVER=right` to build the binaries alone in `build/x86_64/`.

### Reading a live QPP service

The base image above covers boot and program launch. For signal reads, use a target running [QPP](https://github.com/qnx/qnx-posix-publish-subscribe/blob/b5ca892f37464bea4ff88db3fdbbb2cc651da6a8/qpp/README.md) with the corresponding catalog. Place `fl-reader` in the working directory and supply the service mount point if it differs from `/dev/qpp`.

```sh
./fl-reader --metadata /dev/qpp > signals.tmp && mv signals.tmp signals.json
```

Copy the successful capture back to the host and check that deployment’s metadata.

```sh
./signalfit.py readers/qpp.csv signals.json --driver right --intent readers/dashboard.json
```

A capture covers only the requested paths. A missing entry is reported as `UNCHECKED`. When the check passes and a publisher has supplied values, run `./fl-reader --read /dev/qpp` on the target. The client requests QPP datatype validation at open and checks the byte count of each binary read. It reads each signal once. It never writes to the service.

## Catalog sources and licence

The [download script](scripts/catalogs.sh) pins the [QNX Signal Service reference catalog](https://github.com/qnx/qnx-posix-publish-subscribe/blob/b5ca892f37464bea4ff88db3fdbbb2cc651da6a8/signal-framework/signal-service/etc/signal_catalog.json) and COVESA VSS [3.0](https://github.com/COVESA/vehicle_signal_specification/releases/tag/v3.0), [4.0](https://github.com/COVESA/vehicle_signal_specification/releases/tag/v4.0) and [6.1](https://github.com/COVESA/vehicle_signal_specification/releases/tag/v6.1). The VSS releases are reference comparisons. The layouts are explicit inputs to the checks. A catalog match establishes compatibility with those declarations only.

The project code is [MIT licensed](LICENSE). The external catalogs remain under their respective upstream terms and are downloaded separately.
