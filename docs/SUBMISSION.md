# Developer Tooling & Host Tools

Will your dashboard still read the driver’s door when the steering wheel moves to the other side?

A developer can move a dashboard between two cars and read a valid door signal from the wrong side. SignalFit compares the declared reads with the car’s signal catalog and with the dashboard’s requirements before generating the C bindings. Reviewers can switch the driving position, inspect each finding and download the result.

## Evidence available on the host

| What to inspect | Where to look |
| --- | --- |
| The dashboard requirement and the original hard-coded door | `readers/dashboard.json`, `readers/original.csv` |
| Input versions and digests | `scripts/catalogs.sh`, function `fetch` |
| QPP catalog and metadata capture support | `signalfit.py`, functions `catalog` and `flatten` |
| Path, role, unit and scalar type checks | `signalfit.py`, function `check` |
| Checked CSV to C bindings | `signalfit.py`, function `header`, and the Makefile target `bindings` |
| QPP hidden metadata paths and one record per signal | `src/reader.c`, functions `open_signal`, `metadata` and `main` |
| QPP datatype validation at open and atomic binary read | `src/reader.c`, macro `READ_SIGNAL`, functions `sample` and `read_once` |
| Reproducible comparison | `demo.py`, function `compare`, and `src/report.html`, function `render` |
| Host tests with controlled files | `tests/test_signalfit.py`, classes `CatalogTests` and `ReaderTests` |

## Target evidence

The [Makefile](../Makefile) builds both binaries with qcc from SDP 8.0.6 using `gcc_ntox86_64`. [vm-create.sh](../scripts/vm-create.sh) adds them to an x86_64 system image and [vm-run.sh](../scripts/vm-run.sh) starts QEMU with KVM. The [console capture](evidence/target-info.txt) records `uname -a`, `pidin info`, the successful `ChannelCreate` and `ChannelDestroy` test from [hello.c](../src/hello.c), the reader's usage message and the QEMU acceleration status.

The remaining target check is to capture metadata and published values from a running QPP service.
