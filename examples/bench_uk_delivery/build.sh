#!/bin/sh
# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
set -eu
project_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$project_root"
export MICROKIT_SDK=${MICROKIT_SDK:-"$project_root/dep/microkit/release/microkit-sdk-2.3.0-dev"}
cargo build --manifest-path dep/microkit/Cargo.toml -p microkit-tool --offline
if [ "$#" -eq 0 ]; then
    set -- qemu_virt_aarch64:smp-debug maaxboard:smp-debug maaxboard:smp-benchmark
fi
for target in "$@"; do
    board=${target%:*}
    config=${target#*:}
    runtime="$project_root/dep/microkit/build/$board/$config/libmicrokit"
    mkdir -p "$runtime"
    make -B -C dep/microkit/libmicrokit BUILD_DIR="$runtime" ARCH=aarch64 \
        TARGET_TRIPLE=aarch64-none-elf GCC_CPU=cortex-a53 SEL4_SDK="$MICROKIT_SDK/board/$board/$config"
    cp "$runtime/libmicrokit.a" "$MICROKIT_SDK/board/$board/$config/lib/"
    cp dep/microkit/libmicrokit/include/microkit.h "$MICROKIT_SDK/board/$board/$config/include/"
    for backend in pd vm; do
        make -C examples/bench_uk_delivery MICROKIT_BOARD="$board" MICROKIT_CONFIG="$config" BACKEND="$backend" all
    done
done
