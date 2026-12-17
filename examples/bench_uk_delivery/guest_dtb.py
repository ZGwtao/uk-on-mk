# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
import argparse
from pathlib import Path
p = argparse.ArgumentParser()
p.add_argument('--board', required=True)
p.add_argument('--output', required=True, type=Path)
a = p.parse_args()
gic = '''gic: interrupt-controller@8000000 {
    compatible = "arm,gic-400"; interrupt-controller; #interrupt-cells = <3>;
    reg = <0 0x8000000 0 0x1000>, <0 0x8010000 0 0x1000>;
};'''
if a.board == 'maaxboard':
    gic = '''gic: interrupt-controller@38800000 {
        compatible = "arm,gic-v3"; interrupt-controller; #interrupt-cells = <3>;
        reg = <0 0x38800000 0 0x10000>, <0 0x38880000 0 0x20000>;
    };'''
a.output.write_text('''/dts-v1/;
/ {
    compatible = "linux,dummy-virt";
    #address-cells = <2>; #size-cells = <2>; interrupt-parent = <&gic>;
    chosen { bootargs = "ukdelivery"; };
    psci { compatible = "arm,psci-0.2"; method = "hvc"; };
    memory@40000000 { device_type = "memory"; reg = <0 0x40000000 0 0x08000000>; };
    cpus { #address-cells = <1>; #size-cells = <0>;
        cpu@0 { device_type = "cpu"; compatible = "arm,cortex-a53"; reg = <0>; };
    };
    timer { compatible = "arm,armv8-timer";
        interrupts = <1 13 4>, <1 14 4>, <1 11 4>, <1 10 4>;
        always-on;
    };
''' + gic + '\n};\n')
