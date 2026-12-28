# The system of the test VM: a kernel, udev, and the tools that isolx-helper runs
FROM ubuntu:26.04
RUN apt-get update -qq && DEBIAN_FRONTEND=noninteractive apt-get install -y -qq --no-install-recommends \
	linux-image-virtual udev kmod mount util-linux fdisk dosfstools exfatprogs ntfs-3g e2fsprogs udftools \
	wimtools genisoimage xz-utils zstd unzip bzip2 libqt6core6t64 \
	&& rm -rf /var/lib/apt/lists/* /usr/share/doc /usr/share/man /usr/share/locale
COPY init /vminit
