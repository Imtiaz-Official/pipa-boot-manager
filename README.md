# pipa_utils

v0.1.0 First release

Tools for the Xiaomi Pad 6 (`pipa`).

## Teto bootloader

![teto bootloader menu](img/teto_bootloader.jpg)

- [teto_bootloader/](teto_bootloader/) — boot selector on `boot_b`; config and kernels live on GPT `cust` under `/teto`.
- [teto_bootloader/README.md](teto_bootloader/README.md) — how to build, flash, and use teto.
- [android_boot/](android_boot/) — initramfs, kernel cmdline, and copying kernels onto `cust`.

Android stays on slot A. teto does not mount `userdata`.
