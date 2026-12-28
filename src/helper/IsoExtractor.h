/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2025 Pete Batard (Rufus iso.c: ExtractISO, iso_extract_files)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include "core/ConfigPatch.h"

#include <QByteArray>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>
#include <cstdint>
#include <functional>

namespace isolx {

struct ExtractStats {
	uint64_t files = 0;
	uint64_t bytes = 0;
	uint64_t skipped = 0;
	QList<QPair<QString, QByteArray>> md5;  // ExtractOptions::computeMd5: ("/path", hex digest)
	QStringList patched;                    // config files changed by fixConfig ("/path")
	QStringList splitWims;                  // first parts of the split WIMs ("/sources/install.swm")
};

struct ExtractOptions {
	int fs = 0;
	uint64_t totalBytes = 0;   // projected size, for progress
	bool computeMd5 = false;   // hash files while they are copied (to create md5sum.txt)
	// FAT: split /sources/install.wim|esd when larger than this (Rufus: has_4GB_file == 0x11)
	bool splitInstallWim = false;
	uint64_t splitThreshold = 4ull * 1024 * 1024 * 1024;
	// (path in the image, destination .swm, size, progress in %, error)
	std::function<bool(const QString&, const QString&, uint64_t, const std::function<void(int)>&, QString*)> splitWim;
	// Linux config workarounds (Rufus fix_config): persistence options, label, etc.
	bool patchConfigs = false;
	ConfigFixContext fix;
	bool hasEfiSyslinux = true;  // false: copy /efi/boot/isolinux.cfg to syslinux.cfg (Tails)
};

// Copy every file of the image to 'destDir' (a mounted file system of type fs).
// totalBytes is the projected size, for progress.
bool extractIso(const QString& image, const QString& destDir, int fs, uint64_t totalBytes,
                ExtractStats* stats, QString* error);
bool extractIso(const QString& image, const QString& destDir, const ExtractOptions& opts,
                ExtractStats* stats, QString* error);

}  // namespace isolx
