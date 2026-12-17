#!/usr/bin/env bash
# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
set -euo pipefail
root=$(cd "$(dirname "$0")/../../.." && pwd)
output=${1:?usage: run_pd.sh OUTPUT_DIRECTORY}
mkdir -p "$output"
output=$(cd "$output" && pwd)
sdk=${MICROKIT_SDK:-$root/dep/microkit/release/microkit-sdk-2.3.0-dev}
queue=${MACHINE_QUEUE:-/home/hope/wsp/machine_queue/mq.sh}
system=${MACHINE_QUEUE_SYSTEM:-vb_105}
run_image() {
    local config=$1 backend=$2 name=$3
    "$queue" run -s "$system" -d 420 \
        -c 'DELIVERY\|PASS: all sequences, payloads and resumptions verified' \
        -e 'BENCH_DIAGNOSTIC_END|MON\|ERROR' \
        -f "$sdk/board/x86_64_generic/$config/elf/sel4.elf" \
        -f "$root/examples/bench_uk_delivery/build/x86_64_generic/$config/$backend/loader-padded.img" \
        -l "$output/$name.log" > "$output/$name-queue.log" 2>&1
    python3 "$root/examples/bench_uk_delivery/analyze.py" "$output/$name.log" \
        --validate-only --output "$output/$name-analysis"
}
run_image smp-debug pd-vb105 pd-debug
if [[ ${FREQUENCY_PROBE:-0} == 1 ]]; then
    run_image smp-benchmark pd-frequency pd-frequency
fi
for repeat in 1 2 3; do
    run_image smp-benchmark pd "pd-$repeat"
done

if [[ ${FREQUENCY_PROBE:-0} == 1 ]]; then
    run_image smp-benchmark pd-frequency pd-frequency-after
fi
