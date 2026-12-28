/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2025 Pete Batard (Rufus drive.c: CreatePartition layout rules)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "PartitionTable.h"

#include "core/Types.h"
#include "core/Util.h"

#include <QRandomGenerator>
#include <QStringList>
#include <QUuid>
#include <cstring>

namespace isolx {

namespace gpt {
const char* const ESP = "C12A7328-F81F-11D2-BA4B-00A0C93EC93B";
const char* const MS_BASIC_DATA = "EBD0A0A2-B9E5-4433-87C0-68B6B72699C7";
const char* const MS_RESERVED = "E3C9E316-0B5C-4DB8-817D-F92DF00215AE";
const char* const LINUX_DATA = "0FC63DAF-8483-4772-8E79-3D69D8477DE4";

static QByteArray swapMixedEndian(QByteArray b)
{
	// RFC 4122 big endian <-> GPT on-disk: first three fields are little endian
	std::swap(b[0], b[3]);
	std::swap(b[1], b[2]);
	std::swap(b[4], b[5]);
	std::swap(b[6], b[7]);
	return b;
}

QByteArray guidFromString(const QString& s)
{
	return swapMixedEndian(QUuid(s).toRfc4122());
}

QString guidToString(const QByteArray& b)
{
	return QUuid::fromRfc4122(swapMixedEndian(b)).toString(QUuid::WithoutBraces).toUpper();
}

QByteArray randomGuid()
{
	return swapMixedEndian(QUuid::createUuid().toRfc4122());
}
}  // namespace gpt

uint32_t crc32(const uint8_t* data, size_t len, uint32_t crc)
{
	static uint32_t table[256];
	static bool init = false;
	if (!init) {
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t c = i;
			for (int k = 0; k < 8; k++)
				c = (c & 1) ? (0xEDB88320U ^ (c >> 1)) : (c >> 1);
			table[i] = c;
		}
		init = true;
	}
	crc = ~crc;
	for (size_t i = 0; i < len; i++)
		crc = table[(crc ^ data[i]) & 0xFF] ^ (crc >> 8);
	return ~crc;
}

namespace {

template <typename T>
void put(QByteArray& b, int off, T v)
{
	for (size_t i = 0; i < sizeof(T); i++)
		b[off + (int)i] = (char)((uint64_t)v >> (8 * i));
}

// CHS address for an LBA (255 heads, 63 sectors), 0xFEFFFF past cylinder 1023
void putChs(QByteArray& b, int off, uint64_t lba)
{
	const uint64_t heads = 255, spt = 63;
	uint64_t c = lba / (heads * spt);
	if (c > 1023) {
		b[off] = (char)0xFE;
		b[off + 1] = (char)0xFF;
		b[off + 2] = (char)0xFF;
		return;
	}
	uint64_t h = (lba / spt) % heads;
	uint64_t s = (lba % spt) + 1;
	b[off] = (char)h;
	b[off + 1] = (char)((s & 0x3F) | ((c >> 2) & 0xC0));
	b[off + 2] = (char)(c & 0xFF);
}

void putMbrEntry(QByteArray& mbr, int index, uint8_t status, uint8_t type, uint64_t start, uint64_t size)
{
	const int off = 0x1BE + index * 16;
	const uint64_t maxLba = 0xFFFFFFFFULL;
	if (start > maxLba)
		start = maxLba;
	if (start + size > maxLba)
		size = maxLba - start;
	mbr[off] = (char)status;
	putChs(mbr, off + 1, start);
	mbr[off + 4] = (char)type;
	putChs(mbr, off + 5, start + size - 1);
	put<uint32_t>(mbr, off + 8, (uint32_t)start);
	put<uint32_t>(mbr, off + 12, (uint32_t)size);
}

uint64_t alignDown(uint64_t v, uint64_t a) { return a ? (v / a) * a : v; }
uint64_t alignUp(uint64_t v, uint64_t a) { return a ? ((v + a - 1) / a) * a : v; }

}  // namespace

uint8_t mbrTypeForFs(int fs)
{
	switch (fs) {
	case FS_FAT16: return 0x0E;   // FAT16 LBA
	case FS_FAT32: return 0x0C;   // FAT32 LBA
	case FS_NTFS:
	case FS_EXFAT:
	case FS_UDF:
	case FS_REFS: return 0x07;
	case FS_EXT2: case FS_EXT3: case FS_EXT4: return 0x83;
	default: return 0x0C;
	}
}

int PartitionLayout::indexOf(const QString& role) const
{
	for (size_t i = 0; i < parts.size(); i++)
		if (parts[i].role == role)
			return (int)i;
	return -1;
}

QString PartitionLayout::describe() const
{
	static const char* const names[] = { "MBR", "GPT", "Super Floppy Disk" };
	QStringList s;
	s << QStringLiteral("Partition scheme: %1, sector size: %2, %3 sectors").arg(names[scheme]).arg(sectorSize).arg(totalSectors);
	for (size_t i = 0; i < parts.size(); i++) {
		const auto& p = parts[i];
		s << QStringLiteral("  Partition %1 (%2): start %3, size %4 (%5)%6").arg(i + 1).arg(p.role)
			.arg(p.startLba * sectorSize).arg(p.sizeLba * sectorSize).arg(formatSize(p.sizeLba * sectorSize))
			.arg(scheme == PS_GPT ? ", type " + gpt::guidToString(p.typeGuid) :
				QStringLiteral(", type 0x%1%2").arg(p.mbrType, 2, 16, QChar('0')).arg(p.active ? ", active" : ""));
	}
	return s.join('\n');
}

bool computeLayout(const LayoutRequest& req, PartitionLayout* out, QString* error)
{
	PartitionLayout l;
	l.scheme = req.scheme;
	l.sectorSize = req.sectorSize ? req.sectorSize : 512;
	l.totalSectors = req.diskSize / l.sectorSize;
	const uint64_t ss = l.sectorSize;
	if (l.totalSectors < (8 * MB) / ss) {
		*error = "The device is too small";
		return false;
	}
	if (req.scheme == PS_SFD) {
		*out = l;
		return true;
	}
	const bool oldBios = req.oldBiosFixes && req.scheme == PS_MBR;
	constexpr uint64_t kTrack = 63;  // sectors, with the geometry every BIOS uses for USB drives
	const uint64_t align = oldBios ? kTrack : std::max<uint64_t>(1, MB / ss);
	const uint64_t entriesSectors = (128 * 128) / ss;
	uint64_t firstUsable = 1, endSector = l.totalSectors;  // end is exclusive
	if (req.scheme == PS_GPT) {
		firstUsable = 2 + entriesSectors;
		endSector = l.totalSectors - 1 - entriesSectors;  // last usable + 1
	}
	if (req.scheme == PS_MBR && l.totalSectors > 0xFFFFFFFFULL) {
		// The MBR can't address more than 2^32 sectors: leave the rest unused
		endSector = 0xFFFFFFFFULL;
	}

	uint64_t mainStart = std::max(alignUp(firstUsable, align), align);
	const uint64_t cluster = std::max<uint64_t>(1, req.clusterSize / ss);
	if (oldBios)
		// Rufus: one track, rounded up to the cluster size, and twice that so that GRUB2 fits
		mainStart = alignUp(kTrack, cluster) * 2;
	uint64_t mainEnd = endSector;

	PartitionSpec esp, msr;
	if (req.scheme == PS_GPT && req.espSize) {
		esp.startLba = mainStart;
		esp.sizeLba = alignUp((req.espSize + ss - 1) / ss, align);
		esp.typeGuid = gpt::guidFromString(gpt::ESP);
		esp.name = "EFI System Partition";
		esp.role = "esp";
		mainStart += esp.sizeLba;
	}
	if (req.scheme == PS_GPT && req.msrSize) {
		msr.startLba = mainStart;
		msr.sizeLba = alignUp((req.msrSize + ss - 1) / ss, align);
		msr.typeGuid = gpt::guidFromString(gpt::MS_RESERVED);
		msr.name = "Microsoft Reserved Partition";
		msr.role = "msr";
		mainStart += msr.sizeLba;
	}

	PartitionSpec uefi;
	if (req.uefiNtfsSize) {
		uint64_t n = (req.uefiNtfsSize + ss - 1) / ss;
		uint64_t start = alignDown(endSector - n, align);
		uefi.startLba = start;
		uefi.sizeLba = n;
		uefi.mbrType = 0xEF;
		// Not an ESP type on GPT: Windows Setup fails with two ESPs (see Rufus drive.c)
		uefi.typeGuid = gpt::guidFromString(gpt::MS_BASIC_DATA);
		uefi.attributes = gpt::ATTR_NO_DRIVE_LETTER;
		uefi.name = "UEFI:NTFS";
		uefi.role = "uefi-ntfs";
		mainEnd = start;
	}
	PartitionSpec compat;
	if (oldBios && !req.uefiNtfsSize) {
		// Some old BIOSes only boot from a drive with more than one partition
		compat.startLba = alignDown(endSector - kTrack, kTrack);
		compat.sizeLba = kTrack;
		compat.mbrType = 0xEA;  // RUFUS_EXTRA_PARTITION_TYPE
		compat.name = "BIOS Compatibility";
		compat.role = "compat";
		mainEnd = compat.startLba;
	}
	PartitionSpec persistence;
	if (req.persistenceSize) {
		uint64_t n = alignUp((req.persistenceSize + ss - 1) / ss, align);
		uint64_t start = alignDown(mainEnd - n, align);
		persistence.startLba = start;
		persistence.sizeLba = mainEnd - start;
		persistence.mbrType = 0x83;
		persistence.typeGuid = gpt::guidFromString(gpt::LINUX_DATA);
		persistence.name = "Linux Persistence";
		persistence.role = "persistence";
		mainEnd = start;
	}
	if (oldBios && mainEnd > mainStart)
		mainEnd = mainStart + alignDown(alignDown(mainEnd - mainStart, kTrack), cluster);
	if (mainEnd <= mainStart + align) {
		*error = "The device is too small for this layout";
		return false;
	}
	PartitionSpec main;
	main.startLba = mainStart;
	main.sizeLba = mainEnd - mainStart;
	main.mbrType = mbrTypeForFs(req.fs);
	main.active = req.bootable;
	main.typeGuid = gpt::guidFromString(isExt(req.fs) ? gpt::LINUX_DATA : gpt::MS_BASIC_DATA);
	main.name = "Main Data Partition";
	main.role = "main";
	if (esp.sizeLba)
		l.parts.push_back(esp);
	if (msr.sizeLba)
		l.parts.push_back(msr);
	l.parts.push_back(main);
	if (req.persistenceSize)
		l.parts.push_back(persistence);
	if (req.uefiNtfsSize)
		l.parts.push_back(uefi);
	if (compat.sizeLba)
		l.parts.push_back(compat);
	l.diskSignature = QRandomGenerator::global()->generate() | 1;
	l.diskGuid = gpt::randomGuid();
	for (auto& p : l.parts)
		if (p.uniqueGuid.isEmpty())
			p.uniqueGuid = gpt::randomGuid();
	*out = l;
	return true;
}

std::vector<DiskWrite> buildPartitionTable(const PartitionLayout& l)
{
	std::vector<DiskWrite> w;
	const uint64_t ss = l.sectorSize;
	if (l.scheme == PS_SFD)
		return w;

	QByteArray mbr((int)ss, '\0');
	mbr[510] = (char)0x55;
	mbr[511] = (char)0xAA;

	if (l.scheme == PS_MBR) {
		put<uint32_t>(mbr, 0x1B8, l.diskSignature);
		for (size_t i = 0; i < l.parts.size() && i < 4; i++) {
			const auto& p = l.parts[i];
			putMbrEntry(mbr, (int)i, p.active ? 0x80 : 0x00, p.mbrType, p.startLba, p.sizeLba);
		}
		w.emplace_back(0, mbr);
		return w;
	}

	// GPT: protective MBR
	putMbrEntry(mbr, 0, 0x00, 0xEE, 1, l.totalSectors - 1);
	w.emplace_back(0, mbr);

	const uint64_t entriesSectors = (128 * 128) / ss;
	QByteArray entries(128 * 128, '\0');
	for (size_t i = 0; i < l.parts.size() && i < 128; i++) {
		const auto& p = l.parts[i];
		const int off = (int)i * 128;
		memcpy(entries.data() + off, p.typeGuid.constData(), 16);
		memcpy(entries.data() + off + 16, p.uniqueGuid.constData(), 16);
		put<uint64_t>(entries, off + 32, p.startLba);
		put<uint64_t>(entries, off + 40, p.startLba + p.sizeLba - 1);
		put<uint64_t>(entries, off + 48, p.attributes);
		const QString name = p.name.left(36);
		for (int k = 0; k < name.size(); k++)
			put<uint16_t>(entries, off + 56 + k * 2, name[k].unicode());
	}
	const uint32_t entriesCrc = crc32(reinterpret_cast<const uint8_t*>(entries.constData()), (size_t)entries.size());
	const uint64_t lastLba = l.totalSectors - 1;

	auto header = [&](uint64_t current, uint64_t backup, uint64_t entriesLba) {
		QByteArray h((int)ss, '\0');
		memcpy(h.data(), "EFI PART", 8);
		put<uint32_t>(h, 8, 0x00010000);
		put<uint32_t>(h, 12, 92);
		put<uint64_t>(h, 24, current);
		put<uint64_t>(h, 32, backup);
		put<uint64_t>(h, 40, 2 + entriesSectors);              // first usable
		put<uint64_t>(h, 48, lastLba - 1 - entriesSectors);    // last usable
		memcpy(h.data() + 56, l.diskGuid.constData(), 16);
		put<uint64_t>(h, 72, entriesLba);
		put<uint32_t>(h, 80, 128);
		put<uint32_t>(h, 84, 128);
		put<uint32_t>(h, 88, entriesCrc);
		put<uint32_t>(h, 16, crc32(reinterpret_cast<const uint8_t*>(h.constData()), 92));
		return h;
	};
	w.emplace_back(1 * ss, header(1, lastLba, 2));
	w.emplace_back(2 * ss, entries);
	w.emplace_back((lastLba - entriesSectors) * ss, entries);
	w.emplace_back(lastLba * ss, header(lastLba, 1, lastLba - entriesSectors));
	return w;
}

}  // namespace isolx
