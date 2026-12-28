/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2025 Pete Batard (Rufus drive.c: CreatePartition layout rules)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * MBR and GPT partition table builder. Replaces IOCTL_DISK_SET_DRIVE_LAYOUT_EX.
 * It only produces byte blocks and their offsets, so it can be tested on
 * image files without any device.
 */
#pragma once

#include <QByteArray>
#include <QString>
#include <cstdint>
#include <utility>
#include <vector>

namespace isolx {

struct PartitionSpec {
	uint64_t startLba = 0;
	uint64_t sizeLba = 0;
	uint8_t mbrType = 0;
	bool active = false;
	QByteArray typeGuid;    // 16 bytes, on-disk (mixed endian) GPT layout
	QByteArray uniqueGuid;  // 16 bytes, random if empty
	uint64_t attributes = 0;
	QString name;           // GPT partition name
	QString role;           // "main", "uefi-ntfs", "esp", "msr", "persistence", "compat"
};

struct PartitionLayout {
	int scheme = 0;  // PS_MBR / PS_GPT / PS_SFD
	uint32_t sectorSize = 512;
	uint64_t totalSectors = 0;
	uint32_t diskSignature = 0;  // MBR
	QByteArray diskGuid;         // GPT, on-disk layout
	std::vector<PartitionSpec> parts;
	int indexOf(const QString& role) const;
	QString describe() const;
};

using DiskWrite = std::pair<uint64_t, QByteArray>;  // byte offset, data

namespace gpt {
// GUID string ("C12A7328-F81F-11D2-BA4B-00A0C93EC93B") to on-disk bytes
QByteArray guidFromString(const QString& s);
QString guidToString(const QByteArray& b);
QByteArray randomGuid();
extern const char* const ESP;           // EFI System Partition
extern const char* const MS_BASIC_DATA; // Microsoft basic data (FAT, NTFS, exFAT)
extern const char* const MS_RESERVED;   // MSR
extern const char* const LINUX_DATA;
constexpr uint64_t ATTR_NO_DRIVE_LETTER = 0x8000000000000000ULL;
}  // namespace gpt

uint32_t crc32(const uint8_t* data, size_t len, uint32_t crc = 0);

struct LayoutRequest {
	int scheme = 0;
	uint32_t sectorSize = 512;
	uint64_t diskSize = 0;
	int fs = 1;                   // FsType of the main partition
	bool bootable = false;        // sets the MBR active flag
	uint64_t uefiNtfsSize = 0;    // bytes, 0 = no UEFI:NTFS partition
	uint64_t persistenceSize = 0; // bytes, 0 = none
	uint64_t espSize = 0;         // bytes, 0 = none. The EFI system partition of Windows To Go
	uint64_t msrSize = 0;         // bytes, 0 = none. Microsoft wants one on a GPT disk Windows runs from
	// MBR, Rufus "Add fixes for old BIOSes": partitions aligned to tracks of 63 sectors, the first
	// one right after the boot code, and a small extra partition at the end
	bool oldBiosFixes = false;
	uint32_t clusterSize = 0;     // bytes: the first partition is aligned to it with oldBiosFixes
};

// Compute partitions the way Rufus does: 1 MiB alignment, main partition first (after the ESP
// and the MSR, for Windows To Go), the small UEFI:NTFS partition at the end of the disk.
bool computeLayout(const LayoutRequest& req, PartitionLayout* out, QString* error);
// The blocks to write for a layout. Includes protective MBR, primary and backup GPT.
std::vector<DiskWrite> buildPartitionTable(const PartitionLayout& layout);
uint8_t mbrTypeForFs(int fs);

}  // namespace isolx
