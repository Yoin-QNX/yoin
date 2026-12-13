QCC ?= qcc
VARIANT ?= gcc_ntox86_64
CFLAGS ?= -O2 -std=c11 -Wall -Wextra -Werror
BIN = build/x86_64
.PHONY: all check-sdk clean demo report summary test host-test
all: check-sdk $(BIN)/yoin $(BIN)/yoin-recorder

check-sdk:
	@command -v "$(QCC)" >/dev/null || { echo 'Source ~/qnx800/qnxsdp-env.sh first.' >&2; exit 2; }

$(BIN)/yoin: src/yoin.c src/common.h src/protocol.h Makefile | check-sdk
	mkdir -p $(BIN)
	$(QCC) -V$(VARIANT) $(CFLAGS) -D_QNX_SOURCE $< -o $@

$(BIN)/yoin-recorder: src/recorder.c src/common.h src/protocol.h Makefile | check-sdk
	mkdir -p $(BIN)
	$(QCC) -V$(VARIANT) $(CFLAGS) -D_QNX_SOURCE $< -o $@

clean:
	rm -rf build

demo: all
	python3 scripts/run.py demo

test: all host-test
	python3 scripts/run.py test

host-test:
	python3 -m unittest discover -s tests

report:
	python3 scripts/yoin.py report

summary:
	python3 scripts/yoin.py summary
