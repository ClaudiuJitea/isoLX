/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Verification after writing: everything is read back from the drive, not from the page
 * cache, and compared with what was written. It finds worn out and fake capacity drives.
 */
#pragma once

#include <QByteArray>
#include <QHash>
#include <QList>
#include <QString>
#include <cstdint>

namespace isolx {

struct BlockDigest {
	uint64_t offset = 0;
	uint32_t length = 0;
	QByteArray hash;
};

BlockDigest digestBlock(uint64_t offset, const char* data, size_t length);
// Reads the blocks back and compares them. The device must have been flushed.
bool verifyBlocks(const QString& devicePath, const QList<BlockDigest>& digests, QString* error);
// Compares files of the freshly mounted 'root' with their MD5 ("/path" -> hex digest)
bool verifyFiles(const QString& root, const QHash<QString, QByteArray>& expected, QString* error);

}  // namespace isolx
