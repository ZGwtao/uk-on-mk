#!/bin/sh
# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
# Reuse frozen receiver ELFs; add only source-side post-window full quantiles.
set -eu
project_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$project_root"
sdk=${MICROKIT_SDK:-"$project_root/dep/microkit/release/microkit-sdk-2.3.0-dev"}
export MICROKIT_SDK="$sdk"
queue=${MACHINE_QUEUE:-/home/hope/wsp/machine_queue/mq.sh}
system=${MACHINE_QUEUE_SYSTEM:-maaxboard1}
output=${1:-"$project_root/plot/2026-12-14-unikraft-delivery"}
board=${AUDIT_BOARD:-maaxboard}
config=${AUDIT_CONFIG:-smp-benchmark}
board_dir="$sdk/board/$board/$config"
example="$project_root/examples/bench_uk_delivery"
mkdir -p "$output"
output=$(CDPATH= cd -- "$output" && pwd)
for backend in pd vm; do
    formal="$example/build/$board/$config/$backend"
    audit="$example/build/$board/$config/$backend-fullstats"
    mkdir -p "$audit"
    cp "$formal/receiver.elf" "$formal/bench.system" "$audit/"
    vm=0
    if [ "$backend" = vm ]; then
        vm=1
    fi
    clang -target aarch64-none-elf -mcpu=cortex-a53 -mstrict-align -mno-outline-atomics \
        -mgeneral-regs-only -ffreestanding -nostdlib -g -O3 -std=gnu11 \
        -Wall -Werror -Wno-unused-parameter -Wno-unused-function \
        -I"$board_dir/include" -I"$example" -DBOARD_"$board" \
        -DBACKEND_VM="$vm" -DBENCH_FULL_STATS=1 -DBENCH_DURATION_MS=100 \
        -DBENCH_SAMPLES=512 -DBENCH_REPEATS=3 \
        -c "$example/source.c" -o "$audit/source.o"
    ld.lld -L"$board_dir/lib" "$audit/source.o" -lmicrokit -Tmicrokit.ld -o "$audit/source.elf"
    "$project_root/dep/microkit/target/debug/microkit" "$audit/bench.system" \
        --search-path "$audit" --board "$board" --config "$config" \
        -o "$audit/loader.img" -r "$audit/report.txt"
    if [ "${AUDIT_BUILD_ONLY:-0}" = 1 ]; then
        continue
    fi
    "$queue" run -s "$system" -f "$audit/loader.img" \
        -c 'DELIVERY\|PASS: all sequences, payloads and resumptions verified' \
        -e 'BENCH_DIAGNOSTIC_END|MON\|ERROR' -d 180 \
        -l "$output/maaxboard-$backend-fullstats.log" > "$output/queue-$backend-fullstats.log" 2>&1
    python3 "$example/analyze.py" --validate-only --output "$output/validation-$backend-fullstats" \
        "$output/maaxboard-$backend-fullstats.log"
    echo "FULL_STATS_COMPLETE: $backend"
done
