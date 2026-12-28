#!/bin/bash
# Runs in the VM, as root: every kind of job, on an emulated USB stick (/dev/sda)
HELPER=/host/isolx-helper
IMAGE=/host/test.iso
D=/dev/sda
SIZE=$(blockdev --getsize64 $D)
COMMON="\"version\":1,\"device\":\"$D\",\"expectedSize\":\"$SIZE\",\"quickFormat\":true,\"clusterSize\":4096"
ISO="$COMMON,\"mode\":\"iso\",\"bootType\":3,\"imagePath\":\"$IMAGE\",\"label\":\"TEST\",\"verifyWrite\":true"
MBR='"partitionScheme":0,"targetSystem":0,"dualBiosUefi":true'
GPT='"partitionScheme":1,"targetSystem":1'

result() { # name, status
	[ "$2" = 0 ] && echo "PASS $1" || { echo "FAIL $1"; tail -n 5 "/out/$1.log"; }
}
job() { # name, JSON: runs the helper as pkexec does
	rm -f /tmp/in
	mkfifo /tmp/in
	exec 3<>/tmp/in
	printf '%s\n' "$2" >&3
	PKEXEC_UID=0 $HELPER <&3 >"/out/$1.log" 2>&1
	local r=$?
	exec 3>&-
	return $r
}
works() { job "$1" "$2"; result "$1" $?; }
refused() { job "$1" "$2"; [ $? = 1 ]; result "$1" $?; }
check() { local n=$1; shift; "$@" >"/out/$n.log" 2>&1; result "$n" $?; }
same_files() { # partition: holds the files of the image
	mkdir -p /mnt/iso /mnt/usb
	mount -o loop,ro $IMAGE /mnt/iso && mount -o ro "$1" /mnt/usb || return 1
	(cd /mnt/iso && find . -type f -exec cmp {} /mnt/usb/{} \;) 2>&1 | grep . && r=1 || r=0
	umount /mnt/usb /mnt/iso
	return $r
}

works iso-fat32 "{$ISO,$MBR,\"fs\":1,\"extendedLabel\":true}"
check iso-fat32-files same_files ${D}1
check iso-fat32-fsck fsck.fat -n ${D}1
works iso-ntfs "{$ISO,$GPT,\"fs\":2,\"extraPartitions\":4}"
check iso-ntfs-files same_files ${D}1
works iso-exfat "{$ISO,$GPT,\"fs\":4,\"extraPartitions\":4}"
check iso-exfat-files same_files ${D}1
works iso-old-bios "{$ISO,$MBR,\"fs\":1,\"oldBiosFixes\":true}"
check iso-old-bios-partition sh -c "sfdisk -d $D | grep -q 'size= *63, type=ea'"

works dd "{$COMMON,\"mode\":\"dd\",\"bootType\":3,\"imagePath\":\"$IMAGE\",\"verifyWrite\":true}"
check dd-content cmp -n "$(stat -c %s $IMAGE)" $IMAGE $D
for f in img vhd vhdx; do
	works save-$f "{$COMMON,\"mode\":\"save\",\"bootType\":0,\"imagePath\":\"/out/saved.$f\",\"saveFormat\":\"$f\"}"
done
check save-content cmp /out/saved.img $D
works freedos "{$COMMON,\"mode\":\"format\",\"bootType\":2,$MBR,\"fs\":1,\"label\":\"DOS\",\"checkBadBlocks\":true,\"detectFakes\":true}"
for fs in 0:fat16 1:fat32 2:ntfs 3:udf 4:exfat 6:ext2 7:ext3 8:ext4; do
	works "format-${fs#*:}" "{$COMMON,\"mode\":\"format\",\"bootType\":0,\"partitionScheme\":0,\"targetSystem\":0,\"fs\":${fs%:*},\"label\":\"X\",\"clusterSize\":0}"
done

# What must not be written
mkfs.ext4 -q -F $D && mkdir -p /mnt/usb && mount $D /mnt/usb && cp $IMAGE /mnt/usb/x.iso
refused image-on-target "{$COMMON,\"mode\":\"dd\",\"bootType\":3,\"imagePath\":\"/mnt/usb/x.iso\"}"
check image-on-target-kept cmp $IMAGE /mnt/usb/x.iso
umount /mnt/usb
refused other-size "{\"version\":1,\"mode\":\"dd\",\"device\":\"$D\",\"expectedSize\":\"12345\",\"bootType\":3,\"imagePath\":\"$IMAGE\"}"
refused system-disk "{\"version\":1,\"mode\":\"dd\",\"device\":\"/dev/vda\",\"expectedSize\":\"$(blockdev --getsize64 /dev/vda)\",\"bootType\":3,\"imagePath\":\"$IMAGE\"}"

works eject "{$COMMON,\"mode\":\"format\",\"bootType\":0,\"partitionScheme\":0,\"targetSystem\":0,\"fs\":1,\"label\":\"X\",\"ejectWhenDone\":true}"
check eject-no-medium sh -c "! blockdev --getsize64 $D"
