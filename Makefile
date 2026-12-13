QCC ?= qcc
VARIANT ?= gcc_ntox86_64
CFLAGS ?= -O2 -std=c11 -Wall -Wextra -Werror
BIN = build/x86_64
.PHONY: all check-sdk clean
all: check-sdk $(BIN)/afterreply $(BIN)/crc-service

check-sdk:
	@command -v "$(QCC)" >/dev/null || { echo 'Source ~/qnx800/qnxsdp-env.sh first.' >&2; exit 2; }

$(BIN)/afterreply: src/afterreply.c src/common.h src/protocol.h Makefile | check-sdk
	mkdir -p $(BIN)
	$(QCC) -V$(VARIANT) $(CFLAGS) -D_QNX_SOURCE $< -o $@

$(BIN)/crc-service: src/service.c src/common.h src/protocol.h Makefile | check-sdk
	mkdir -p $(BIN)
	$(QCC) -V$(VARIANT) $(CFLAGS) -D_QNX_SOURCE $< -o $@

clean:
	rm -rf build

.PHONY: demo report test
demo:
	./scripts/demo.sh

report:
	python3 scripts/report.py

test:
	python3 -m unittest discover -s tests -v
	./scripts/demo.sh --test
