/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2025 Pete Batard (Rufus iso.c: check_iso_props, ExtractISO scan)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Image analysis: fills an ImageReport for ISO/UDF images, raw disk images,
 * compressed disk images and fixed VHDs.
 */
#pragma once

#include "core/Types.h"

#include <atomic>

namespace isolx {

// Detects a compressed image from magic bytes. Returns "gz", "xz", "zst", "bz2", "zip" or empty.
QString detectCompression(const QByteArray& header);
// Command line that decompresses 'path' to stdout, e.g. {"xz", "-dc", path}. Empty if unsupported.
QStringList decompressorCommand(const QString& compression, const QString& path);

// Scan an image. 'cancel' may be set from another thread to abort.
// Returns false with *error set if the file can't be used.
// Port of GetSyslinuxVersion(): version (major << 8 | minor) of an isolinux.bin or
// ldlinux.sys buffer, 0 if not found. *str is "6.03", *ext the extra version ("/pre20").
uint16_t syslinuxVersion(const QByteArray& buf, QString* str, QString* ext = nullptr);
// Port of GetGrubVersion() and sanitize_label()
QString grubVersion(const QByteArray& buf, uint8_t hasGrub2, const QString& isoLabel, QString* rawVersion = nullptr);
QString sanitizeLabel(const QString& label);
QStringList grubFilesystems(const QByteArray& buf);

bool scanImage(const QString& path, ImageReport* report, QString* error, const std::atomic_bool* cancel = nullptr);

}  // namespace isolx
