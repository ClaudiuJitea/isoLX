/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * File system creation through the standard mkfs tools. Replaces FormatEx
 * (fmifs.dll), VDS, Rufus's own FAT32 formatter and its ext2fs code.
 */
#pragma once

#include <QString>
#include <cstdint>

namespace isolx {

struct FormatRequest {
	QString target;           // partition (or whole disk for SFD)
	int fs = 1;
	uint32_t clusterSize = 0; // bytes, 0 = default
	uint32_t sectorSize = 512;
	QString label;
	bool quick = true;
	int64_t startSector = -1; // partition start in sectors ("hidden sectors" for the boot code), -1 = let mkfs find it
	QString populateDir;      // ext only: copy this directory's content into the new file system (mke2fs -d)
};

bool formatPartition(const FormatRequest& req, QString* error);
// The persistence partition (Rufus format.c + format_ext.c): ext3 labeled "casper-rw" for
// Ubuntu-like images, else "persistence" with a "persistence.conf" ("/ union") for Debian-like ones
bool formatPersistence(const QString& target, bool casper, uint32_t sectorSize, bool quick, QString* error);
// Kernel file system type for mount(2), and mount options
QString mountType(int fs);
QString mountOptions(int fs);

}  // namespace isolx
