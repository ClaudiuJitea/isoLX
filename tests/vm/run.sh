#!/bin/bash
# Tests isolx-helper as root on an emulated USB stick, in a virtual machine: no real drive is used.
#
#   tests/vm/run.sh BUILD_DIR [IMAGE.iso]
#
# Needs docker (to make the system of the VM), qemu-system-x86_64 with /dev/kvm, and mkfs.ext4.
# isolx-helper must run on the Ubuntu release of tests/vm/Dockerfile. Without an image, a small
# one is made with genisoimage. The files are in WORK (default: BUILD_DIR/vm-test).
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
BUILD=$(cd "${1:?usage: run.sh BUILD_DIR [IMAGE.iso]}" && pwd)
WORK=${WORK:-$BUILD/vm-test}
PATH=$PATH:/usr/sbin:/sbin
mkdir -p "$WORK/host" "$WORK/out"

if [ ! -f "$WORK/system.img" ]; then
	docker build -q -t isolx-vm-test "$HERE" >/dev/null
	c=$(docker create isolx-vm-test true)
	rm -rf "$WORK/root" && mkdir "$WORK/root"
	docker export "$c" | tar xf - -C "$WORK/root" --exclude='dev/*'
	docker rm "$c" >/dev/null
	cp "$(ls "$WORK"/root/boot/vmlinuz-* | tail -n 1)" "$WORK/vmlinuz"
	mkdir -p "$WORK"/root/{host,out}
	truncate -s 1500M "$WORK/system.tmp"
	mkfs.ext4 -q -E root_owner=0:0 -d "$WORK/root" "$WORK/system.tmp"
	rm -rf "$WORK/root"
	mv "$WORK/system.tmp" "$WORK/system.img"
fi

rm -rf "$WORK/host/res" && cp -r "$HERE/../../res" "$WORK/host/res"
cp "$BUILD/isolx-helper" "$HERE/guest.sh" "$WORK/host/"
if [ -n "${2:-}" ]; then
	cp "$2" "$WORK/host/test.iso"
else
	t=$(mktemp -d)
	mkdir -p "$t/efi/boot" "$t/Dir with spaces"
	head -c 5000 /dev/urandom > "$t/efi/boot/bootx64.efi"
	head -c 20000000 /dev/urandom > "$t/Dir with spaces/data.bin"
	genisoimage -quiet -R -J -V TEST -o "$WORK/host/test.iso" "$t"
	rm -rf "$t"
fi
rm -f "$WORK/stick.img" "$WORK"/out/*
truncate -s "${STICK_SIZE:-600M}" "$WORK/stick.img"
TMPDIR=$WORK timeout "${VM_TIMEOUT:-300}" qemu-system-x86_64 -enable-kvm -cpu host -smp 2 -m 1024 -nographic -no-reboot -monitor none -net none \
	-kernel "$WORK/vmlinuz" -append "root=/dev/vda ro console=ttyS0 quiet loglevel=3 init=/vminit" \
	-drive "file=$WORK/system.img,format=raw,if=virtio,snapshot=on" \
	-virtfs "local,path=$WORK/host,mount_tag=host,security_model=none,readonly=on" \
	-virtfs "local,path=$WORK/out,mount_tag=out,security_model=none" \
	-device qemu-xhci -drive "if=none,id=stick,format=raw,file=$WORK/stick.img,cache=unsafe,discard=unmap,detect-zeroes=unmap" \
	-device usb-storage,drive=stick,removable=on </dev/null >"$WORK/console.log" 2>&1 || true
rm -f "$WORK/stick.img" "$WORK"/out/saved.*
tr -d '\r' <"$WORK/console.log" | grep -aE "^(PASS|FAIL)|^\{" || true
passed=$(grep -ac '^PASS' "$WORK/console.log" || true)
expected=$(grep -acE '^PASS|^FAIL' "$WORK/console.log" || true)
echo "$passed of $expected passed (the logs are in $WORK/out)"
grep -aq '^PASS eject-no-medium' "$WORK/console.log" && [ "$passed" = "$expected" ]
