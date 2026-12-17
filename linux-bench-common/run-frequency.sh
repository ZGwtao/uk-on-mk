#!/bin/sh
# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
set -eu
if [ "$#" -ne 3 ]; then
    echo "Usage: $0 RECEIVER_CPU SOURCE_CPU OUTPUT_DIR" >&2
    exit 2
fi
if [ "$(id -u)" -ne 0 ]; then
    echo 'Run as root: reading CPU MSRs and opening CPU-wide perf counters require privileges.' >&2
    exit 1
fi
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
receiver=$1
source=$2
output=$3
if [ ! -r "/dev/cpu/$receiver/msr" ]; then
    modprobe msr
fi
mkdir -p "$output"
output=$(CDPATH= cd -- "$output" && pwd)
{
    date -u
    uname -a
    lscpu
    cat /proc/cmdline
    for cpu in "$receiver" "$source"; do
        for name in topology/thread_siblings_list cpufreq/scaling_driver cpufreq/scaling_governor cpufreq/scaling_min_freq cpufreq/scaling_max_freq cpufreq/energy_performance_preference; do
            path="/sys/devices/system/cpu/cpu$cpu/$name"
            if [ -r "$path" ]; then
                echo "$path"
                cat "$path"
            fi
        done
    done
    for path in /sys/devices/system/cpu/intel_pstate/status /sys/devices/system/cpu/intel_pstate/no_turbo /sys/devices/system/cpu/intel_pstate/min_perf_pct /sys/devices/system/cpu/intel_pstate/max_perf_pct /proc/sys/kernel/nmi_watchdog; do
        if [ -r "$path" ]; then
            echo "$path"
            cat "$path"
        fi
    done
    sha256sum "$root/linux-signal-bench/signal-frequency" "$root/linux-kvm-bench/kvm-frequency"
} > "$output/environment.txt" 2>&1
for backend in signal kvm; do
    "$root/linux-$backend-bench/$backend-frequency" "$receiver" "$source" 100 512 3 > "$output/$backend-frequency.log" 2>&1
    tail -1 "$output/$backend-frequency.log"
done
echo "FREQUENCY_RUN_COMPLETE: $output"
