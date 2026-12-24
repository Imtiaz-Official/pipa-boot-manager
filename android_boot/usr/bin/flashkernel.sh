#!/bin/bash
# Copy mainline boot files onto GPT cust under /teto. Never flash boot_a/boot_b.

set -euo pipefail

KERNEL_ID="${KERNEL_ID:-arch}"
DEST_ROOT="${DEST_ROOT:-/mnt/cust}"
IMAGE_FILE="/boot/Image"
if [[ ! -s "$IMAGE_FILE" && -s /boot/vmlinuz-linux-pipa ]]; then
	IMAGE_FILE="/boot/vmlinuz-linux-pipa"
fi
DTB_FILE="/boot/dtbs/qcom/sm8250-xiaomi-pipa.dtb"
INITRD_FILE="/boot/initramfs.img"
CMDLINE_FILE="/boot/cmdline.txt"

if [[ ! -s "$IMAGE_FILE" ]]; then
	echo "Error: uncompressed ARM64 Image not found at /boot/Image" >&2
	exit 1
fi
if [[ ! -s "$DTB_FILE" ]]; then
	echo "Error: $DTB_FILE missing" >&2
	exit 1
fi
if [[ ! -s "$INITRD_FILE" ]]; then
	echo "Error: $INITRD_FILE missing" >&2
	exit 1
fi
if [[ ! -s "$CMDLINE_FILE" ]]; then
	echo "Error: $CMDLINE_FILE missing" >&2
	exit 1
fi

if [[ ! -d "$DEST_ROOT/teto" ]]; then
	/usr/bin/mount-cust.sh "$DEST_ROOT"
fi

DEST="$DEST_ROOT/teto/$KERNEL_ID"
mkdir -p "$DEST"
# teto currently loads a raw ARM64 Image (magic ARM\x64).
if ! python3 -c "import sys; d=open(sys.argv[1],'rb').read(64); sys.exit(0 if len(d)>=60 and d[56:60]==b'ARM\\x64' else 1)" "$IMAGE_FILE"; then
	echo "Error: $IMAGE_FILE is not a raw ARM64 Image; teto does not unpack vmlinuz yet" >&2
	exit 1
fi

cp -f "$IMAGE_FILE" "$DEST/Image"
cp -f "$INITRD_FILE" "$DEST/initramfs.img"
cp -f "$DTB_FILE" "$DEST/dtb"

if [[ ! -f "$DEST_ROOT/teto/teto.cfg" ]]; then
	CMDLINE=$(tr '\n' ' ' < "$CMDLINE_FILE" | sed 's/[[:space:]]*$//')
	cat > "$DEST_ROOT/teto/teto.cfg" <<EOF
default $KERNEL_ID
timeout 0

entry android
  title Android

entry $KERNEL_ID
  title Arch Linux
  kernel PARTLABEL=cust:/teto/$KERNEL_ID/Image
  initrd PARTLABEL=cust:/teto/$KERNEL_ID/initramfs.img
  dtb    PARTLABEL=cust:/teto/$KERNEL_ID/dtb
  cmdline $CMDLINE
EOF
fi

sync
echo "Updated $DEST on cust (boot_a/boot_b left untouched)"
