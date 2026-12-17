<!-- Copyright 2026, UNSW
     SPDX-License-Identifier: CC-BY-SA-4.0 -->

# Shared build utilities

`pad_boot_module.py` pads an ELF initialiser module to at least 16 MiB so
GRUB does not place a small x86 boot module inside a gap between the kernel's
loadable segments. It preserves every original byte and does not shrink inputs
larger than the requested minimum. This is boot packaging, not a workload or
kernel configuration change.

```sh
python3 scripts/pad_boot_module.py --input loader.img --output loader-padded.img
```

The x86 bare-PD delivery, Unikraft PD boot, and Unikraft PD/libvmm delivery
examples share this utility. Each example still owns its generated system
metadata and build directory.

`ensure-sddf.sh` prepares the repository's sDDF dependency for existing builds.
