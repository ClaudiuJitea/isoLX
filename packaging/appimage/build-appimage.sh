#!/bin/sh
# Builds isoLX-<version>-<arch>.AppImage
#
# Needs linuxdeploy, linuxdeploy-plugin-qt and appimagetool (https://github.com/linuxdeploy,
# https://github.com/AppImage/appimagetool): in the PATH, or set LINUXDEPLOY, APPIMAGETOOL.
# Qt 6 development files must be installed (qmake6 is used to find Qt).
#
# The AppImage bundles isoLX and Qt. The tools isoLX runs (mkfs.*, sfdisk, wimlib-imagex,
# mtools...) are used from the host system, as with a normal install.
set -eu
SRC="$(cd "$(dirname "$0")/../.." && pwd)"
BUILD="${BUILD:-$SRC/build-appimage}"
APPDIR="$BUILD/AppDir"
ARCH="$(uname -m)"
LINUXDEPLOY="${LINUXDEPLOY:-linuxdeploy}"
APPIMAGETOOL="${APPIMAGETOOL:-appimagetool}"

rm -rf "$APPDIR"
cmake -S "$SRC" -B "$BUILD" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr \
	${ISOLX_UPDATE_URL:+-DISOLX_UPDATE_URL="$ISOLX_UPDATE_URL"}
cmake --build "$BUILD" -j"$(nproc)"
DESTDIR="$APPDIR" cmake --install "$BUILD"

# Qt libraries and plugins (platform, image formats, TLS for the downloads)
export QMAKE="${QMAKE:-qmake6}"
export EXTRA_QT_PLUGINS="tls;networkinformation"
"$LINUXDEPLOY" --appdir "$APPDIR" \
	--executable "$APPDIR/usr/bin/isolx" \
	--executable "$APPDIR/usr/libexec/isolx/isolx-helper" \
	--desktop-file "$APPDIR/usr/share/applications/org.isolx.isoLX.desktop" \
	--icon-file "$APPDIR/usr/share/icons/hicolor/256x256/apps/isolx.png" \
	--plugin qt

# Our AppRun dispatches to the helper (see AppRun)
rm -f "$APPDIR/AppRun"
cp "$SRC/packaging/appimage/AppRun" "$APPDIR/AppRun"
chmod +x "$APPDIR/AppRun"

VERSION="$(sed -n 's/^project(isoLX VERSION \([0-9.]*\).*/\1/p' "$SRC/CMakeLists.txt")"
ARCH="$ARCH" "$APPIMAGETOOL" "$APPDIR" "$BUILD/isoLX-$VERSION-$ARCH.AppImage"
echo "Built $BUILD/isoLX-$VERSION-$ARCH.AppImage"
