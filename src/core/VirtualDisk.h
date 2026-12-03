/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * VHD and VHDX virtual disks. Rufus mounts them with the Windows VirtDisk API to
 * read them (VhdMountImageAndGetSize) and to save a drive (CreateVirtualDisk);
 * isoLX reads and writes the formats itself:
 *  - VHD: Microsoft "Virtual Hard Disk Image Format Specification" v1.0
 *  - VHDX: Microsoft [MS-VHDX] v2.0
 * Differencing disks are not supported (Rufus can't use them either: the parent
 * would have to be found).
 */
#pragma once

#include <QByteArray>
#include <QString>

#include <cstdint>
#include <vector>

namespace isolx {

// CRC-32C (Castagnoli), the checksum of VHDX structures
uint32_t crc32c(const void* data, size_t len, uint32_t crc = 0);

class VirtualDiskReader {
public:
	enum class Type { None, VhdFixed, VhdDynamic, Vhdx };

	VirtualDiskReader() = default;
	VirtualDiskReader(const VirtualDiskReader&) = delete;
	VirtualDiskReader& operator=(const VirtualDiskReader&) = delete;
	~VirtualDiskReader();

	// Returns true for a VHD/VHDX we can read. Returns false with an empty *error
	// when the file is not a virtual disk, or with *error set when it is one we
	// can't read (differencing disk, VHDX log that needs replaying, corruption).
	bool open(const QString& path, QString* error);
	void close();
	Type type() const { return m_type; }
	QString typeName() const;
	uint64_t size() const { return m_size; }  // virtual disk size in bytes
	// Reads virtual disk bytes. Unallocated areas read as zeros.
	bool read(uint64_t offset, void* buf, size_t len, QString* error);

private:
	bool openVhd(QString* error);
	bool openVhdx(QString* error);
	bool readVhdBlock(uint64_t block, uint32_t inBlock, char* out, size_t len, QString* error);
	bool readVhdxBlock(uint64_t block, uint32_t inBlock, char* out, size_t len, QString* error);
	bool preadAll(uint64_t off, void* buf, size_t len, QString* error);

	int m_fd = -1;
	uint64_t m_fileSize = 0;
	Type m_type = Type::None;
	uint64_t m_size = 0;
	uint32_t m_blockSize = 0;
	// VHD dynamic
	std::vector<uint32_t> m_vhdBat;   // sector of each block, 0xFFFFFFFF: not allocated
	uint32_t m_vhdBitmapSize = 0;     // bytes before each block's data
	int64_t m_cachedBitmapBlock = -1;
	QByteArray m_cachedBitmap;
	// VHDX
	std::vector<uint64_t> m_vhdxBat;
	uint64_t m_chunkRatio = 0;
};

// The 512-byte footer of a fixed VHD of 'size' bytes (data + footer = a fixed VHD)
QByteArray makeVhdFixedFooter(uint64_t size);

// Writes a dynamic VHDX while a disk is read in order. Blocks that are all zeros
// are not stored. The file must be seekable.
class VhdxWriter {
public:
	static constexpr uint32_t kBlockSize = 32 * 1024 * 1024;  // Windows' default

	bool create(int fd, uint64_t diskSize, uint32_t physicalSectorSize, QString* error);
	// The next block of the disk: kBlockSize bytes, except for the last one
	bool writeBlock(const char* data, size_t len, QString* error);
	// Writes the block allocation table. The file is complete after this.
	bool finish(QString* error);
	uint64_t storedBlocks() const { return m_stored; }

private:
	bool pwriteAll(uint64_t off, const void* data, size_t len, QString* error);

	int m_fd = -1;
	uint64_t m_diskSize = 0;
	uint64_t m_payloadBlocks = 0;
	uint64_t m_chunkRatio = 0;
	uint64_t m_nextBlock = 0;
	uint64_t m_nextFileOffset = 0;
	uint64_t m_batOffset = 0;
	uint64_t m_stored = 0;
	std::vector<uint64_t> m_bat;
};

}  // namespace isolx
