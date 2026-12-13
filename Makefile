PYTHON ?= python3
QCC ?= qcc
VARIANT ?= gcc_ntox86_64
DRIVER ?= right
READER ?= readers/qpp.csv
INTENT ?= readers/dashboard.json
SOURCE ?= catalogs/qpp.json
CFLAGS ?= -std=c11 -O2 -Wall -Wextra

.PHONY: all check-sdk catalogs demo test clean host bindings
all: check-sdk bindings
	mkdir -p build/x86_64
	$(QCC) -V$(VARIANT) $(CFLAGS) -D_QNX_SOURCE src/hello.c -o build/x86_64/hello
	$(QCC) -V$(VARIANT) $(CFLAGS) -D_QNX_SOURCE -Ibuild src/reader.c -o build/x86_64/fl-reader

check-sdk:
	@command -v "$(QCC)" >/dev/null || { echo 'qcc missing. Source ~/qnx800/qnxsdp-env.sh first.' >&2; exit 2; }

catalogs:
	./scripts/catalogs.sh

catalogs/qpp.json catalogs/vss3.json catalogs/vss4.json catalogs/vss6.json: catalogs

bindings: $(SOURCE)
	mkdir -p build
	$(PYTHON) signalfit.py "$(READER)" "$(SOURCE)" --intent "$(INTENT)" --driver "$(DRIVER)" --format header > build/bindings.h.tmp
	mv build/bindings.h.tmp build/bindings.h

host: bindings
	$(CC) $(CFLAGS) -D_POSIX_C_SOURCE=200809L -Ibuild src/reader.c -o build/host-reader

demo: catalogs
	$(PYTHON) demo.py

test: catalogs
	$(PYTHON) -m unittest discover -s tests -v

clean:
	rm -rf build

.PHONY: priority-probe
priority-probe: check-sdk
	mkdir -p build/x86_64
	$(QCC) -V$(VARIANT) $(CFLAGS) -Werror -D_QNX_SOURCE research/priority/probe.c -o build/x86_64/probe
