# Pipa Boot Manager (`teto_bootloader`)

AArch64 bare-metal dual/multi-boot selector running in place of `boot_b` on Xiaomi Pad 6 (`pipa`).

## Building

Requires `gcc-aarch64-linux-gnu`, `mkbootimg`, and `gzip`:

```bash
make -C teto_bootloader clean all
```

Outputs `pipa_boot_manager.img` (plus a symlink/copy `teto_bootloader.img` for backward-compatible tooling).

To regenerate the antialiased bitmap font headers from TTFs:

```bash
python3 teto_bootloader/gen_ui_assets.py
```

## Flashing to Slot B

Keep HyperOS / Android intact on Slot A (`boot_a`), flash Pipa Boot Manager to `boot_b`, and set `boot_b` active:

```bash
fastboot flash boot_b teto_bootloader/pipa_boot_manager.img
fastboot set_active b
fastboot reboot
```

## Configuration (`pipa-boot.cfg`)

See [`pipa-boot.cfg.example`](pipa-boot.cfg.example). If omitted, Pipa Boot Manager automatically detects Ubuntu, Fedora, and Arch Linux installations under `/boot/` on ext4/f2fs/fat32 partitions alongside HyperOS (`boot_a`) and Fastboot mode.
