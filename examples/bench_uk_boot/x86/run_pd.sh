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
for config in smp-debug smp-benchmark; do
    "$queue" run -s vb_105 -d 420 \
        -c 'BOOT\|PASS: fresh images reached main and allocator/RAMFS checks passed' \
        -e 'BOOT\|FAIL|MON\|ERROR' \
        -f "$sdk/board/x86_64_generic/$config/elf/sel4.elf" \
        -f "$root/examples/bench_uk_boot/build/x86_64_generic/$config/pd/loader-padded.img" \
        -l "$output/pd-$config.log" > "$output/pd-$config-queue.log" 2>&1
done
