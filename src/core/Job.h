/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * A Job is everything the privileged helper needs to know to prepare a drive.
 * The GUI builds it, serializes it to one JSON line and sends it to the helper.
 */
#pragma once

#include "core/Types.h"

#include <QJsonObject>

namespace isolx {

struct Job {
	// Format: no image (non bootable, or FreeDOS/Syslinux/GRUB... boot selections)
	// SaveImage: read the device into imagePath (Rufus's 💾 button); nothing is written to the device
	enum class Mode { Format, IsoExtract, DDImage, SaveImage };

	Mode mode = Mode::Format;
	QString device;           // /dev/sdb
	uint64_t expectedSize = 0;  // device size seen by the GUI, re-checked by the helper
	int partitionScheme = PS_MBR;
	int targetSystem = TT_BIOS;
	bool dualBiosUefi = false;
	int fs = FS_FAT32;
	uint32_t clusterSize = 0;  // 0 = tool default
	QString label;
	bool quickFormat = true;
	int bootType = BT_NON_BOOTABLE;
	QString imagePath;
	QString compression;      // DD mode: decompressor to use
	uint8_t extraPartitions = 0;
	bool zeroDrive = false;   // Ctrl+Alt+Z in Rufus: zero the whole drive
	bool verbose = false;
	// BIOS boot (phase 2)
	bool allowDualUefiBios = false;  // Rufus Alt+E: Windows images get a dual BIOS+UEFI setup
	bool useCustomMbr = true;        // Rufus Alt+A: MBR that asks to boot from USB if a HDD is present
	// Downloaded boot files (paths in the user's cache, read by the helper as that user).
	// Empty: use the files that come with isoLX.
	QString ldlinuxSys, ldlinuxBss;  // Syslinux matching the image
	QString ldlinuxC32;              // Syslinux 6 boot selection
	QString grub2Core;               // GRUB core.img matching the image
	QString grldr;                   // Grub4DOS boot selection
	QString dosKeyboard = "us";      // FreeDOS
	int dosCodepage = 437;
	// Bad blocks check (phase 3), before anything is written. Destructive.
	bool checkBadBlocks = false;
	int badBlocksType = 0;           // Rufus's passes combo: 0 = 1 pass, 1 = 2 passes, 2/3/4 = 4 passes SLC/MLC/TLC
	bool detectFakes = true;         // Rufus Alt+B: write block numbers to detect fake capacity drives
	// Linux persistence (phase 5): size of the ext partition, 0 = none
	uint64_t persistenceSize = 0;
	// Set by the helper, not serialized: the image path the user chose (imagePath becomes /proc/<pid>/fd/N)
	QString originalImagePath;
	// Windows (phase 4)
	int unattendFlags = 0;           // UNATTEND_* options chosen in the Windows User Experience dialog
	QString unattendXml;             // the answer file (created by the GUI, with the user's locale)
	bool validateMd5 = false;        // Rufus "Enable runtime UEFI media validation"
	// Read everything back once written, and compare it with the image
	bool verifyWrite = false;
	// Rufus "Create extended label and icon files": autorun.inf + autorun.ico
	bool extendedLabel = false;
	// Rufus "Add fixes for old BIOSes (extra partition, align, etc.)", MBR only
	bool oldBiosFixes = false;
	// Windows To Go: the image (edition) of the first install.wim to run from the drive, 0 = no
	int winToGoIndex = 0;
	// Ask the drive to eject its medium at the end: it can then be unplugged
	bool ejectWhenDone = false;
	// SaveImage
	QString saveFormat;              // "img" (raw), "vhd" (fixed) or "vhdx" (dynamic)

	QJsonObject toJson() const;
	static bool fromJson(const QJsonObject& o, Job* job, QString* error);
	QString describe() const;  // one line per option, for the log
};

}  // namespace isolx
