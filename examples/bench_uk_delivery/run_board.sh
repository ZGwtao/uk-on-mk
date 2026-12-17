#!/bin/sh
# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
set -eu
project_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$project_root"
queue=${MACHINE_QUEUE:-/home/hope/wsp/machine_queue/mq.sh}
system=${MACHINE_QUEUE_SYSTEM:-maaxboard1}
output=${1:-"$project_root/plot/2026-12-14-unikraft-delivery"}
mkdir -p "$output"
output=$(CDPATH= cd -- "$output" && pwd)
run_image()
{
    backend=$1
    config=$2
    label=$3
    image="$project_root/examples/bench_uk_delivery/build/maaxboard/$config/$backend/loader.img"
    echo "RUN $label on $system"
    "$queue" run -s "$system" -f "$image" -c 'DELIVERY\|PASS: all sequences, payloads and resumptions verified' \
        -e 'BENCH_DIAGNOSTIC_END|MON\|ERROR' -d 180 \
        -l "$output/$label.log" > "$output/queue-$label.log" 2>&1
    # Some queue runners return zero when their error pattern matches.
    python3 examples/bench_uk_delivery/analyze.py --validate-only \
        --output "$output/validation-$label" "$output/$label.log"
}
for backend in pd vm; do
    run_image "$backend" smp-debug "maaxboard-$backend-debug-final"
done
for boot in 1 2 3; do
    if [ "$boot" = 2 ]; then
        order='vm pd'
    else
        order='pd vm'
    fi
    for backend in $order; do
        run_image "$backend" smp-benchmark "maaxboard-$backend-benchmark-$boot"
    done
done
echo 'BOARD_CAMPAIGN_COMPLETE'
