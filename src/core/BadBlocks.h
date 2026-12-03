/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 1992-1994 Remy Card, Theodore Ts'o and others (e2fsprogs badblocks.c)
 * Copyright © 2011-2026 Pete Batard (Rufus badblocks.c: patterns for flash, fake drive detection)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Destructive read/write bad blocks test (test_rw of e2fsprogs, as Rufus uses it).
 */
#pragma once

#include <QString>
#include <QStringList>

#include <cstdint>
#include <functional>

namespace isolx {

constexpr uint32_t kBadBlockSize = 512 * 1024;   // BADBLOCK_BLOCK_SIZE
constexpr int kBadBlocksTypes = 5;               // 1 pass, 2 passes, 4 passes SLC/MLC/TLC

// Block access. Return the number of whole blocks transferred (0 on error).
class BadBlocksIo {
public:
	virtual ~BadBlocksIo() = default;
	virtual uint64_t readBlocks(uint64_t first, uint64_t count, void* buf) = 0;
	virtual uint64_t writeBlocks(uint64_t first, uint64_t count, const void* buf) = 0;
	virtual void flush() {}
};

struct BadBlocksOptions {
	int type = 0;                // index in the passes combo (Rufus's flash_type / sel)
	bool detectFakes = true;
	uint32_t blockSize = kBadBlockSize;
	uint32_t blocksAtOnce = 64;  // BB_BLOCKS_AT_ONCE
	uint32_t maxBadBlocks = 256; // BB_BAD_BLOCKS_THRESHOLD
	std::function<bool()> cancelled;
	// Overall percentage and Rufus's status text ("Bad Blocks: Write pass 1/2 - 12.34% (0/0/0 errors)")
	std::function<void(double percent, const QString& status)> progress;
	std::function<void(const QString&)> log;
};

struct BadBlocksReport {
	uint32_t bbCount = 0;
	uint32_t readErrors = 0;
	uint32_t writeErrors = 0;
	uint32_t corruptionErrors = 0;
	QStringList details;         // "Block 123: read error", for the report file
	bool aborted = false;        // too many bad blocks
};

int badBlocksPasses(int type);                 // 1, 2 or 4
QString badBlocksPassesName(int type);         // "1 pass", "4 passes for MLC"...
QString badBlocksPatternTip(int type);         // "Test pattern: 0x00, 0xFF, 0x33, 0xCC"

// Port of BadBlocks(). Returns false when cancelled (or on a setup error) before
// any bad block was found, like Rufus.
bool badBlocks(BadBlocksIo& io, uint64_t diskSize, const BadBlocksOptions& opt, BadBlocksReport* report);

}  // namespace isolx
