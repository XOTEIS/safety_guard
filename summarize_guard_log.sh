#!/bin/sh
set -eu

LOG_FILE="${1:-/tmp/guard_wcet_jitter.log}"

if [ ! -f "$LOG_FILE" ]; then
echo "ERROR: Log file not found: $LOG_FILE" >&2
exit 1
fi

awk '
/^SUMMARY / {
label = ""; iters = 0; min_ns = 0; avg_ns = 0; max_ns = 0; jitter_ns = 0; state = 0; reason = 0; silence = 0;
for (i = 2; i <= NF; ++i) {
    split($i, kv, "=");
    if (kv[1] == "label") label = kv[2];
    else if (kv[1] == "iters") iters = kv[2];
    else if (kv[1] == "min_ns") min_ns = kv[2];
    else if (kv[1] == "avg_ns") avg_ns = kv[2];
    else if (kv[1] == "max_ns") max_ns = kv[2];
    else if (kv[1] == "jitter_ns") jitter_ns = kv[2];
    else if (kv[1] == "state") state = kv[2];
    else if (kv[1] == "reason") reason = kv[2];
    else if (kv[1] == "silence_hits") silence = kv[2];
}
printf("RUN %-16s | iters=%-4s min_ns=%-8s avg_ns=%-8s max_ns=%-8s jitter_ns=%-8s state=%s reason=%s silence_hits=%s\n",
       label, iters, min_ns, avg_ns, max_ns, jitter_ns, state, reason, silence);
}
/^PULSE_SUMMARY / {
pid = ""; silence_rx = 0; ok_rx = 0;
for (i = 2; i <= NF; ++i) {
    split($i, kv, "=");
    if (kv[1] == "pid") pid = kv[2];
    else if (kv[1] == "silence_rx") silence_rx = kv[2];
    else if (kv[1] == "ok_rx") ok_rx = kv[2];
}
total_silence_rx += silence_rx;
total_ok_rx += ok_rx;
printf("LISTENER pid=%-8s | silence_rx=%-3s ok_rx=%-3s\n", pid, silence_rx, ok_rx);
}
END {
printf("TOTAL VERIFIED PULSES | silence_rx=%d ok_rx=%d\n", total_silence_rx + 0, total_ok_rx + 0);
}
' "$LOG_FILE"
