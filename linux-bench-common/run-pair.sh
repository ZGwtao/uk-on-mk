#!/bin/sh
# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
set -eu
if [ "$#" -lt 2 ] || [ "$#" -gt 3 ]; then
    echo "Usage: $0 RECEIVER_CPU SOURCE_CPU [OUTPUT_DIR]" >&2
    exit 2
fi
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
receiver=$1
source=$2
output=${3:-"$root/linux-results-$(date +%Y%m%d-%H%M%S)"}
mkdir -p "$output"
output=$(CDPATH= cd -- "$output" && pwd)
if [ ! -r /dev/kvm ] || [ ! -w /dev/kvm ]; then
    echo 'Need read/write access to /dev/kvm before starting the paired campaign.' >&2
    exit 1
fi
{
    date -u
    uname -a
    cat /proc/cmdline
    lscpu
    for cpu in "$receiver" "$source"; do
        for name in topology/thread_siblings_list topology/physical_package_id topology/core_id cpufreq/scaling_governor cpufreq/scaling_driver; do
            path="/sys/devices/system/cpu/cpu$cpu/$name"
            if [ -r "$path" ]; then
                echo "$path"
                cat "$path"
            fi
        done
    done
    for path in /sys/module/kvm_intel/parameters/enable_apicv /sys/module/kvm_intel/parameters/ept /sys/module/kvm_amd/parameters/avic; do
        if [ -r "$path" ]; then
            echo "$path"
            cat "$path"
        fi
    done
    sha256sum "$root/linux-signal-bench/signal-bench" "$root/linux-kvm-bench/kvm-bench"
} > "$output/environment.txt" 2>&1
for run in 1 2 3; do
    if [ "$run" = 2 ]; then
        order='kvm signal'
    else
        order='signal kvm'
    fi
    for backend in $order; do
        echo "Running $backend, process run $run; output: $output/$backend-$run.log"
        "$root/linux-$backend-bench/$backend-bench" "$receiver" "$source" 100 512 1 > "$output/$backend-$run.log" 2>&1
        tail -1 "$output/$backend-$run.log"
    done
done
echo "Completed; copy $output back for analysis."
