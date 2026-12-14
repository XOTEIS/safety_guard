#!/bin/sh
set -eu

GUARD_BIN="${1:-./safety_guard}"
CLIENT_BIN="${2:-./guard_rt_client}"
LOG_FILE="${3:-/tmp/guard_wcet_jitter.log}"

: > "$LOG_FILE"

LISTENER1_ERR="/tmp/guard_listener1.err"
LISTENER2_ERR="/tmp/guard_listener2.err"
LISTENER1_OUT="/tmp/guard_listener1.out"
LISTENER2_OUT="/tmp/guard_listener2.out"
GUARD_OUT="/tmp/guard_server.out"

cleanup() {
kill "${GUARD_PID:-}" 2>/dev/null || true
kill "${L1_PID:-}" 2>/dev/null || true
kill "${L2_PID:-}" 2>/dev/null || true
}
trap cleanup EXIT

echo "[Phase 1] Starting 2 independent MsgReceivePulse listeners..." | tee -a "$LOG_FILE"
"$CLIENT_BIN" --iters 0 --hold-ms 12000 >"$LISTENER1_OUT" 2>"$LISTENER1_ERR" &
L1_PID=$!
"$CLIENT_BIN" --iters 0 --hold-ms 12000 >"$LISTENER2_OUT" 2>"$LISTENER2_ERR" &
L2_PID=$!

sleep 1
TARGET1=$(awk '/PULSE_LISTENER/ {print $NF}' "$LISTENER1_ERR")
TARGET2=$(awk '/PULSE_LISTENER/ {print $NF}' "$LISTENER2_ERR")
echo "Registered targets: $TARGET1 and $TARGET2" | tee -a "$LOG_FILE"

echo "[Phase 2] Launching QNX 8.0 Resource Manager (/dev/safety_guard)..." | tee -a "$LOG_FILE"
"$GUARD_BIN" --pulse-target "$TARGET1" --pulse-target "$TARGET2" >"$GUARD_OUT" 2>&1 &
GUARD_PID=$!
sleep 1

echo "[Phase 3] Concurrent nominal MsgSend RTT/jitter benchmark (2 clients x 200 iters)..." | tee -a "$LOG_FILE"
"$CLIENT_BIN" --iters 200 --sample 120 --bounds -500:500 --budget-ns 5000000 --work-iters 50 --label concurrent_a >>"$LOG_FILE" &
C1_PID=$!
"$CLIENT_BIN" --iters 200 --sample 240 --bounds -500:500 --budget-ns 5000000 --work-iters 50 --label concurrent_b >>"$LOG_FILE" &
C2_PID=$!
wait "$C1_PID" "$C2_PID"

echo "[Phase 4] Injecting sensor bounds violation -> Explainable Silence (state=1, reason=2)..." | tee -a "$LOG_FILE"
"$CLIENT_BIN" --iters 1 --sample 900 --bounds -500:500 --budget-ns 5000000 --work-iters 50 --label bounds_fault >>"$LOG_FILE"

echo "[Phase 5] Verifying latched state without --reset, then resetting to nominal..." | tee -a "$LOG_FILE"
"$CLIENT_BIN" --iters 1 --sample 100 --bounds -500:500 --budget-ns 5000000 --work-iters 50 --label latched_check >>"$LOG_FILE"
"$CLIENT_BIN" --iters 1 --sample 100 --bounds -500:500 --budget-ns 5000000 --work-iters 50 --reset --label reset_ok >>"$LOG_FILE"

echo "[Phase 6] Injecting WCET budget overrun -> Explainable Silence (state=1, reason=1) and reset..." | tee -a "$LOG_FILE"
"$CLIENT_BIN" --iters 1 --sample 100 --bounds -500:500 --budget-ns 1 --work-iters 5000 --label wcet_fault >>"$LOG_FILE"
"$CLIENT_BIN" --iters 1 --sample 100 --bounds -500:500 --budget-ns 5000000 --work-iters 50 --reset --label final_reset >>"$LOG_FILE"

wait "$L1_PID" "$L2_PID" || true
cat "$LISTENER1_OUT" >>"$LOG_FILE"
cat "$LISTENER2_OUT" >>"$LOG_FILE"

echo "[Done] Full verification log written to $LOG_FILE" | tee -a "$LOG_FILE"
