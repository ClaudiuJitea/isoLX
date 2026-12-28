/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2025 Pete Batard <pete@akeo.ie> (Rufus, rufus.h)
 * Copyright © 2026 isoLX contributors (port to Linux/C++)
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * Enums and the image report, ported from Rufus's rufus.h. Values keep the
 * same order as Rufus so the logic ported from rufus.c reads the same.
 */
#pragma once

#include <QString>
#include <QStringList>
#include <cstdint>

namespace isolx {

constexpr uint64_t KB = 1024ULL;
constexpr uint64_t MB = 1024ULL * KB;
constexpr uint64_t GB = 1024ULL * MB;
constexpr uint64_t TB = 1024ULL * GB;

constexpr uint64_t MIN_EXT_SIZE = 256 * MB;
constexpr uint64_t LARGE_FAT32_SIZE = 32 * GB;
constexpr uint64_t MAX_FAT32_SIZE = 2 * TB;
constexpr float FAT32_CLUSTER_THRESHOLD = 1.011f;
constexpr uint32_t SINGLE_CLUSTERSIZE_DEFAULT = 0x00000100;
constexpr const char* STR_NO_LABEL = "NO_LABEL";

// File system indexes (rufus.h: enum fs_type)
enum FsType : int {
	FS_UNKNOWN = -1,
	FS_FAT16 = 0,
	FS_FAT32,
	FS_NTFS,
	FS_UDF,
	FS_EXFAT,
	FS_REFS,
	FS_EXT2,
	FS_EXT3,
	FS_EXT4,
	FS_MAX
};

inline bool isFat(int fs) { return fs == FS_FAT16 || fs == FS_FAT32; }
inline bool isExt(int fs) { return fs >= FS_EXT2 && fs <= FS_EXT4; }
const char* fsName(int fs);        // "FAT32", "NTFS", ...
int fsFromName(const QString& n);  // inverse of fsName, FS_UNKNOWN if not found

// Boot selection (rufus.h: enum boot_type)
enum BootType : int {
	BT_NON_BOOTABLE = 0,
	BT_MSDOS,
	BT_FREEDOS,
	BT_IMAGE,
	BT_SYSLINUX_V4,  // Start of indexes that only display in advanced mode
	BT_SYSLINUX_V6,
	BT_REACTOS,
	BT_GRUB4DOS,
	BT_GRUB2,
	BT_UEFI_NTFS,
	BT_MAX
};

const char* bootTypeName(int bt);  // "FreeDOS", "Syslinux 6.04", ...

// Partition scheme. Rufus uses Microsoft's PARTITION_STYLE_* (MBR=0, GPT=1, RAW=2)
enum PartitionScheme : int {
	PS_MBR = 0,
	PS_GPT = 1,
	PS_SFD = 2,  // "Super Floppy Disk": file system on the whole device, no table
};

// Target system. Rufus has TT_BIOS/TT_UEFI, and shows "BIOS or UEFI" with value TT_BIOS.
enum TargetSystem : int {
	TT_BIOS = 0,
	TT_UEFI,
	TT_MAX
};

enum ImageOption : int {
	IMOP_WIN_STANDARD = 0,
	IMOP_WIN_EXTENDED,
	IMOP_WIN_TO_GO,
};

// Extra partitions (drive.h: XP_*)
enum ExtraPartition : uint8_t {
	XP_MSR = 0x01,
	XP_ESP = 0x02,
	XP_UEFI_NTFS = 0x04,
	XP_COMPAT = 0x08,
	XP_PERSISTENCE = 0x10,
};

enum EfiBootType : uint8_t { EBT_MAIN = 0, EBT_GRUB, EBT_MOKMANAGER, EBT_BOOTMGR };

struct EfiBootEntry {
	uint8_t type = 0;
	QString path;
};

constexpr uint8_t SYMLINKS_RR = 0x01;
constexpr uint8_t SYMLINKS_UDF = 0x02;
constexpr uint16_t WINPE_I386 = 0x0007;
constexpr uint16_t WINPE_AMD64 = 0x0023;
constexpr uint16_t WINPE_MININT = 0x01C0;

// One image of a WIM's XML index (an edition of Windows in install.wim)
struct WimImage {
	int index = 0;             // 1-based, as wimlib and DISM count
	QString name, displayName, description, editionId, arch;
	uint16_t major = 0, minor = 0, build = 0, spBuild = 0;
	uint64_t totalBytes = 0;   // size of the files once applied
	QStringList languages;
	QString label() const;     // DISPLAYNAME, else DESCRIPTION (unofficial images), else "Unknown Windows Version"
};

// Rufus's img_report.win_version: major is 7, 8, 10 or 11 ("marketing" version)
struct WinVersion {
	uint16_t major = 0, minor = 0, build = 0, revision = 0;
	bool isValid() const { return major != 0 && build != 0; }
};

// Port of RUFUS_IMG_REPORT. Field meanings are the same as in Rufus.
struct ImageReport {
	QString path;
	QString label;
	QString cfgPath;           // path to the ISO's isolinux.cfg
	QString reactosPath;       // path to freeldr.sys or setupldr.sys
	QStringList wininstPaths;  // paths to the Windows install image(s)
	QList<EfiBootEntry> efiBootEntries;
	QString efiImgPath;        // path to an efi.img file
	uint64_t imageSize = 0;
	uint64_t projectedSize = 0;  // sum of file sizes when extracted
	uint64_t missingBytes = 0;   // ISO shorter than its declared volume size (an incomplete download)
	bool noBootMarker = false;   // compressed data that doesn't start with an MBR or a GPT
	bool isIso = false;
	bool isUdf = false;
	int8_t isBootableImg = 0;  // > 0: has an MBR/GPT and can be written in DD mode
	bool isVhd = false;
	bool isCompressed = false;
	QString compression;       // "gz", "xz", "zst", "bz2", "zip" or empty
	bool isWindowsImg = false;
	bool disableIso = false;
	uint16_t winpe = 0;
	uint16_t hasEfi = 0;       // bit 0: bootmgr.efi, bit (1+arch): bootARCH.efi
	uint8_t hasMd5sum = 0;
	uint8_t hasSymlinks = 0;
	uint8_t has4GBFile = 0;    // 0x01: any file >= 4GB; 0x11: only install.wim/.esd >= 4GB (splittable)
	bool hasLongFilename = false;
	bool hasDeepDirectories = false;
	bool hasBootmgr = false;
	bool hasBootmgrEfi = false;
	bool hasAutorun = false;
	bool hasEfiSyslinux = false;
	bool hasGrub4dos = false;
	uint8_t hasGrub2 = 0;
	uint8_t hasGrub2Fs = 0;
	bool hasPantherUnattend = false;
	bool hasKolibrios = false;
	bool needsNtfs = false;
	bool usesCasper = false;
	bool usesMinint = false;
	bool hasLdlinuxC32 = false;
	bool rh8Derivative = false;  // Red Hat 8+ derivative (label based): needs inst.repo
	uint16_t slVersion = 0;    // Syslinux/Isolinux version (major << 8 | minor)
	QString slVersionStr;      // "6.03"
	QString slVersionExt;      // extra version, e.g. "/pre20" (Rufus sl_version_ext), may be empty
	QString grub2Version;      // as used in download folder names, e.g. "2.12" or "2.06-nonstandard"
	WinVersion winVersion;     // from the first image of install.wim/.esd
	QList<WimImage> wimImages; // editions in the first install.wim/.esd
	QString bootWimLanguage;   // UI language of boot.wim's setup image (Rufus GetUILanguage), "en-US" if unknown

	// HAS_* / IS_* macros from rufus.h
	bool hasKolibriOS() const { return hasKolibrios; }
	bool hasReactOS() const { return !reactosPath.isEmpty(); }
	bool hasGrub() const { return hasGrub2 || hasGrub4dos; }
	bool hasSyslinux() const { return slVersion != 0; }
	bool hasBootmgrBios() const { return hasBootmgr; }
	bool hasBootmgrAny() const { return hasBootmgr || hasBootmgrEfi; }
	bool hasRegularEfi() const { return hasEfi & 0x7FFE; }
	bool hasWininst() const { return !wininstPaths.isEmpty(); }
	bool hasWinPE() const {
		return ((winpe & WINPE_I386) == WINPE_I386) || ((winpe & WINPE_AMD64) == WINPE_AMD64) ||
		       ((winpe & WINPE_MININT) == WINPE_MININT);
	}
	bool hasWindows() const { return hasBootmgrAny() || usesMinint || hasWinPE(); }
	bool hasFatlessGrub() const { return (hasGrub2 & 0x80) && !(hasGrub2Fs & 0x1); }
	bool hasNtfslessGrub() const { return (hasGrub2 & 0x80) && !(hasGrub2Fs & 0x4); }
	bool isFat32Compat(bool allowDualUefiBios) const {
		return ((has4GBFile == 0 && !hasFatlessGrub()) || (has4GBFile == 0x11 && allowDualUefiBios)) && !needsNtfs;
	}
	bool hasEfiImg() const { return !efiImgPath.isEmpty(); }
	bool isDDBootable() const { return isBootableImg > 0; }
	bool isDDOnly() const { return isBootableImg > 0 && (!isIso || disableIso); }
	bool isEfiBootable() const { return hasEfi != 0; }
	bool isBiosBootable() const {
		return hasBootmgrAny() || hasSyslinux() || hasWinPE() || hasGrub() || hasReactOS() || hasKolibriOS();
	}
	// IS_WINDOWS_1X / IS_WINDOWS_11
	bool isWindows1x() const { return hasBootmgrEfi && winVersion.major >= 10; }
	bool isWindows11() const { return hasBootmgrEfi && winVersion.major >= 11; }
	bool hasWinToGo() const { return hasBootmgrAny() && isEfiBootable() && hasWininst(); }
	bool hasPersistence() const {
		return (hasSyslinux() || hasGrub()) && !(hasWindows() || hasReactOS() || hasKolibriOS());
	}
	bool isValid() const { return isIso || isBootableImg > 0 || isVhd; }
	QString summary() const;  // multi-line, for the log
};

}  // namespace isolx
