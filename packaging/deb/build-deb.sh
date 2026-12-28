#!/bin/sh
# Builds isolx_<version>_<arch>.deb for Debian / Ubuntu.
#
# Needs cmake, g++, qt6-base-dev and dpkg-dev (dpkg-shlibdeps works out the library
# dependencies of the build machine, so build on the oldest release you want to support).
set -eu
SRC="$(cd "$(dirname "$0")/../.." && pwd)"
BUILD="${BUILD:-$SRC/build-deb}"
PKG="$BUILD/pkg"
ARCH="$(dpkg --print-architecture)"
VERSION="$(sed -n 's/^project(isoLX VERSION \([0-9.]*\).*/\1/p' "$SRC/CMakeLists.txt")"
MAINTAINER="${MAINTAINER:-isoLX contributors <https://github.com/ClaudiuJitea/isoLX>}"

rm -rf "$PKG"
cmake -S "$SRC" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
	${ISOLX_UPDATE_URL:+-DISOLX_UPDATE_URL="$ISOLX_UPDATE_URL"}
cmake --build "$BUILD" -j"${JOBS:-$(nproc)}"
DESTDIR="$PKG" cmake --install "$BUILD" --strip
gzip -9n "$PKG/usr/share/man/man1/isolx.1"

mkdir -p "$PKG/usr/share/doc/isolx"
cp "$SRC/README.md" "$PKG/usr/share/doc/isolx/"
cp "$SRC/LICENSE" "$PKG/usr/share/doc/isolx/copyright"

# Library dependencies (Qt, libc...) from the binaries
mkdir -p "$BUILD/debian"
printf 'Source: isolx\n\nPackage: isolx\nArchitecture: any\n' > "$BUILD/debian/control"
SHLIBS="$(cd "$BUILD" && dpkg-shlibdeps -O "$PKG/usr/bin/isolx" "$PKG/usr/libexec/isolx/isolx-helper" \
	| sed -n 's/^shlibs:Depends=//p')"

mkdir -p "$PKG/DEBIAN"
cat > "$PKG/DEBIAN/control" <<EOF
Package: isolx
Version: $VERSION
Architecture: $ARCH
Maintainer: $MAINTAINER
Installed-Size: $(du -sk "$PKG/usr" | cut -f1)
Depends: $SHLIBS, pkexec | policykit-1, dosfstools, exfatprogs, ntfs-3g, e2fsprogs, udev, mount, qt6-svg-plugins
Recommends: wimtools, udftools, xz-utils, zstd, unzip, bzip2
Section: admin
Priority: optional
Homepage: https://github.com/ClaudiuJitea/isoLX
Description: Create bootable USB drives from ISO and disk images
 isoLX is a Linux port of Rufus with a Qt6 interface. It formats USB drives and
 makes them bootable from Linux and Windows ISO images, disk images (raw,
 compressed, VHD, VHDX), FreeDOS or Syslinux.
 .
 It supports ISO (file copy) and DD modes, MBR and GPT, BIOS and UEFI targets,
 UEFI:NTFS, Windows installer customization, persistent partitions for Ubuntu
 and Debian live images, bad block checks and saving a drive to an image.
EOF
cat > "$PKG/DEBIAN/postinst" <<'EOF'
#!/bin/sh
set -e
if [ "$1" = configure ]; then
	command -v gtk-update-icon-cache >/dev/null && gtk-update-icon-cache -q -t /usr/share/icons/hicolor || true
	command -v update-desktop-database >/dev/null && update-desktop-database -q /usr/share/applications || true
fi
EOF
chmod 755 "$PKG/DEBIAN/postinst"

chmod -R u+rwX,go+rX,go-w "$PKG"
OUT="$BUILD/isolx_${VERSION}_${ARCH}.deb"
dpkg-deb --root-owner-group -Zxz --build "$PKG" "$OUT"
echo "Built $OUT"
