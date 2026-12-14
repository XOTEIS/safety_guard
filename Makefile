TARGET ?= aarch64le
QCC ?= qcc
HOST_CC ?= cc

CFLAGS := -O2 -std=c11 -Wall -Wextra -Werror
QNX_CFLAGS := -Vgcc_nto$(TARGET) $(CFLAGS)
LDFLAGS :=

LOG_FILE ?= /tmp/guard_wcet_jitter.log

.PHONY: all test-core summarize-log clean

all: safety_guard guard_rt_client

safety_guard: safety_guard_qnx8.c guard_core.c guard_core.h
$(QCC) $(QNX_CFLAGS) -o $@ safety_guard_qnx8.c guard_core.c $(LDFLAGS)

guard_rt_client: guard_rt_client.c guard_core.h
$(QCC) $(QNX_CFLAGS) -o $@ guard_rt_client.c $(LDFLAGS)

test_guard_core: test_guard_core.c guard_core.c guard_core.h
$(HOST_CC) $(CFLAGS) -o $@ test_guard_core.c guard_core.c

test-core: test_guard_core
./test_guard_core

summarize-log:
./summarize_guard_log.sh $(LOG_FILE)

clean:
rm -f safety_guard guard_rt_client test_guard_core
