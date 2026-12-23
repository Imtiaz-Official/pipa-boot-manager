#!/bin/bash
# Mount GPT partition labeled cust (ext4) for teto kernels/config.
set -euo pipefail

MNT="${1:-/mnt/cust}"
DEV=""
for c in /dev/disk/by-partlabel/cust /dev/block/by-name/cust \
	 /dev/block/bootdevice/by-name/cust; do
	if [[ -b "$c" || -e "$c" ]]; then
		DEV="$c"
		break
	fi
done
if [[ -z "$DEV" ]]; then
	echo "mount-cust: partition cust not found" >&2
	exit 1
fi

mkdir -p "$MNT"
if findmnt -n "$MNT" >/dev/null 2>&1; then
	echo "$MNT already mounted"
	exit 0
fi

mount -o rw,noatime "$DEV" "$MNT"
echo "mounted cust ($DEV) on $MNT"
