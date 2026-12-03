/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2026 Pete Batard (Rufus format.c: WriteMBR, WriteSBR, WritePBR;
 *   syslinux.c: InstallSyslinux; dos.c: ExtractFreeDOS; iso.c: syslinux.cfg)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * BIOS boot records and loaders. All disk I/O takes a file descriptor and a byte
 * offset, so the same code runs on devices and on image files (tests).
 */
#pragma once

#include "core/Types.h"

#include <QByteArray>
#include <QString>

namespace isolx {

// Boot files the GUI downloaded (read as the invoking user). Empty: use isoLX's own.
struct BootFilesData {
	QByteArray ldlinuxSys, ldlinuxBss, ldlinuxC32, grub2Core, grldr;
};

struct BootSetup {
	int bootType = BT_NON_BOOTABLE;
	int partitionScheme = PS_MBR;
	int targetSystem = TT_BIOS;
	int fs = FS_FAT32;
	bool allowDualUefiBios = false;
	bool useCustomMbr = true;
	const ImageReport* img = nullptr;   // BT_IMAGE only
	uint32_t sectorSize = 512;
	uint64_t firstPartOffset = 1024 * 1024;  // bytes: room for the SBR
	QString dosKeyboard = "us";
	int dosCodepage = 437;
	BootFilesData files;
	QString dataDir;                    // override for res/ (tests); empty: findDataFile()

	bool isImage() const { return bootType == BT_IMAGE && img != nullptr; }
};

// What FormatThread does for the selected options
bool needsMbrWrite(const BootSetup& s);      // write MBR + SBR
enum class VolumeBoot { None, Syslinux, Pbr };
VolumeBoot volumeBootKind(const BootSetup& s);

// Port of WriteMBR() and WriteSBR(): fd is the whole disk
bool writeMbr(int diskFd, const BootSetup& s, QString* error);
bool writeSbr(int diskFd, const BootSetup& s, QString* error);
// Port of WritePBR(): fd/offset is the start of the main partition's file system
bool writePbr(int fd, uint64_t volOffset, const BootSetup& s, QString* error);

// Port of InstallSyslinux(), in two steps around the file copy:
// 1. with the file system mounted on mountDir: create ldlinux.sys (+ ADV), and the
//    extra files (ldlinux.c32 for Syslinux 6, mboot.c32 + syslinux.cfg for ReactOS)
bool syslinuxInstallFiles(const QString& mountDir, const BootSetup& s, QString* error);
// 2. with the file system unmounted: map ldlinux.sys's sectors, patch it and write
//    the Syslinux boot sector. FAT only; NTFS uses the mounted variant below.
bool syslinuxPatchVolume(int fd, uint64_t volOffset, const BootSetup& s, QString* error);
// NTFS: the sector map comes from FIEMAP on the mounted file; the boot sector is
// written by syslinuxWriteNtfsBootSector() after unmounting.
bool syslinuxPatchMounted(const QString& mountDir, const BootSetup& s, QByteArray* patchedBss, QString* error);
bool syslinuxWriteBootSector(int fd, uint64_t volOffset, const QByteArray& patchedBss, int fs, QString* error);

// Port of the end of ExtractISO(): /syslinux.cfg that points to the image's config
bool writeSyslinuxCfg(const QString& mountDir, const ImageReport& img, QString* error);
// Port of ExtractFreeDOS() + SetDOSLocale()
bool installFreeDos(const QString& mountDir, const BootSetup& s, QString* error);
// Grub4DOS boot selection: copy grldr
bool installGrub4dos(const QString& mountDir, const BootSetup& s, QString* error);

// Data file from res/ (or s.dataDir)
QByteArray readBootResource(const BootSetup& s, const QString& rel, QString* error);

}  // namespace isolx
