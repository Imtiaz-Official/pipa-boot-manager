# Arch Linux: kernels on `cust`, root on `userdata`

v0.1.0 First release

teto (slot B) reads `/teto/teto.cfg` and kernels from GPT partition `cust`. The Linux rootfs stays on `userdata` in `/linux`.

## Mounting root

1. Cmdline sets `root=PARTLABEL=userdata`.
2. The `android_boot` hook mounts `userdata` as F2FS and `mount --bind`s `/linux`.
3. `etc/mkinitcpio.conf.d/zz-teto.conf` re-adds `android_boot` if `pipa.conf` from `pipa-kernel-hooks` replaces `HOOKS`.

## Kernel updates

`/usr/bin/flashkernel.sh` mounts `cust` and copies `/boot/Image`, initramfs, and DTB to `/teto/arch/`. The cmdline goes into `/teto/teto.cfg`, which is created on first run if it does not exist yet. It does **not** flash `boot_a` or `boot_b`.

`boot_b` stays teto. `boot_a` stays Android.

Manual mount:

```
/usr/bin/mount-cust.sh /mnt/cust
```

## Contents

- `etc/initcpio/hooks/android_boot` — bind `/linux` from `userdata`
- `etc/initcpio/install/android_boot` — mkinitcpio hook
- `etc/mkinitcpio.conf.d/zz-teto.conf` — restores `android_boot` after a `pipa.conf` update
- `usr/bin/mount-cust.sh` — mount GPT `cust`
- `usr/bin/flashkernel.sh` — copy boot files to `cust/teto`
- `boot/cmdline.txt` — cmdline source when creating `teto.cfg`
