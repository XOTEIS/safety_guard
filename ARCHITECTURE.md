# Architecture

- `guard_core.h` / `guard_core.c`: Zero-heap FIPS 202 SHA3-256 and static 256-slot audit ring buffer.
- `safety_guard_qnx8.c`: QNX 8.0 Resource Manager (`/dev/safety_guard`), WCET check via `ClockCycles()`, `SCHED_FIFO`, `PTHREAD_PRIO_INHERIT`, and `MsgSendPulse()`.
- `guard_rt_client.c`: `MsgSend()` benchmark/fault/reset client and `MsgReceivePulse()` listener.
