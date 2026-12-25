# Pipa Boot Manager

Bare-metal dual/multi-boot manager for the **Xiaomi Pad 6 (`pipa`, SM8250-AC)**, forged from [`domin746826/pipa_utils`](https://github.com/domin746826/pipa_utils) (`teto_bootloader`).

![Pipa Boot Manager UI](img/pipa_boot_preview.png)

## Features

- **Landscape OLED UI (`2880×1800`)**: Hardware-rotated 90° CCW framebuffer UI with antialiased Segoe UI / Cascadia Mono typography, hardware keycap hints, and zero bloat (~250 KB payload).
- **Direct Gzip `vmlinuz` Support**: Built-in freestanding RFC 1951/1952 `inflate` decompressor boots both compressed Fedora/Ubuntu `vmlinuz-*` kernels and raw ARM64 `Image` binaries without an intermediate bootloader stage.
- **Zero-Config Multi-OS Auto-Detection**: Scans `PARTLABEL=linux`, `LABEL=ubuntu_pipa`, `LABEL=fedora_pipa`, `LABEL=arch_rootfs`, and `PARTLABEL=cust` for `/boot/pipa-boot.cfg`, legacy `teto.cfg`, or `/boot/vmlinuz-*` + `/etc/os-release` + `/etc/cmdline` automatically.
- **Dynamic Android Slot A Detection**: Reads `boot_a` Android header OS version & security patch level dynamically at boot; HyperOS / Android stays completely untouched on Slot A (`boot_a`), while the Boot Manager runs cleanly on Slot B (`boot_b`).
- **Hardware Controls**:
  - `VOL+` / `VOL-`: Move selection and cancel auto-boot timer
  - `PWR`: Boot selected OS immediately
  - `Hold PWR (1.5s)`: Reboot directly to Qualcomm Fastboot mode

## Build & Flash

See [teto_bootloader/README.md](teto_bootloader/README.md) for toolchain setup, building `pipa_boot_manager.img`, and flashing to `boot_b`.

## Credits

- Upstream bare-metal UFS/SPMI/MMU/Android chainloader foundation: [`domin746826/pipa_utils`](https://github.com/domin746826/pipa_utils)
