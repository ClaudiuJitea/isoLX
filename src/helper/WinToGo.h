/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2013-2026 Pete Batard (Rufus wue.c: SetupWinToGo)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Windows To Go: a Windows that runs from the drive. Rufus lets Windows' own dism and bcdboot do
 * the work. Here the image is applied with wimlib, straight to the NTFS volume, and isoLX copies
 * the boot files and writes the boot configuration store (BCD) itself.
 */
#pragma once

#include "core/Types.h"

#include <QByteArray>
#include <QString>
#include <cstdint>

namespace isolx {

struct PartitionLayout;

// A partition, the way the boot configuration identifies it
struct BcdPartition {
	bool gpt = false;
	QByteArray partitionGuid, diskGuid;  // GPT: 16 bytes each, on-disk layout
	uint64_t offset = 0;                 // MBR: bytes
	uint32_t diskSignature = 0;          // MBR
};
QByteArray bcdDevice(const BcdPartition& p);

struct BcdOptions {
	bool efi = true;           // winload.efi, else winload.exe
	BcdPartition boot;         // where the boot manager is
	BcdPartition windows;      // where Windows is
	QString description;       // shown by the boot manager
	QString locale = "en-US";
	bool winPe = false;        // the image is a Windows PE
};
QByteArray buildBcdStore(const BcdOptions& o);

struct WinToGoRequest {
	QString image;             // the ISO
	QString wimPath;           // install.wim or .esd inside of it
	int imageIndex = 1;
	QString windowsPartition;  // /dev/sdb3, formatted, not mounted
	QString espPartition;      // empty on MBR: the boot files go to the Windows partition
	int flags = 0;             // UNATTEND_*
	QByteArray unattendXml;
};

// wimlib-imagex apply, on the unmounted NTFS volume: keeps permissions, links and streams
bool applyWindowsImage(const WinToGoRequest& r, QString* error);
// The boot files and the BCD, with both volumes mounted. espDir is empty on MBR.
bool installWindowsBoot(const WinToGoRequest& r, const PartitionLayout& layout, const WimImage& windows,
                        const QString& windowsDir, const QString& espDir, QString* error);

}  // namespace isolx
