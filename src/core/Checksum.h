/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Finds the published checksum of an image: in text the user pasted, or in the files that
 * distributions provide next to their images (SHA256SUMS, image.iso.sha256...).
 */
#pragma once

#include <QString>

namespace isolx {

// In the order the checksums are shown
enum HashType { HASH_MD5 = 0, HASH_SHA1, HASH_SHA256, HASH_SHA512, HASH_COUNT };
const char* hashName(int type);  // "SHA-256"

struct ExpectedHash {
	int type = -1;    // HashType, -1: none found
	QString hex;      // lower case
	QString source;   // the file it was read from, empty for pasted text
	bool isValid() const { return type >= 0; }
};

// The checksum in 'text': a bare one, or the line about 'fileName' in the "<hex>  <file>" and
// "SHA256 (<file>) = <hex>" formats. With requireName, a checksum that is not next to the
// file name is ignored; else a single one is accepted.
ExpectedHash parseExpectedHash(const QString& text, const QString& fileName, bool requireName = false);
// Looks for a checksum file in the directory of the image. The strongest checksum wins.
ExpectedHash findChecksumFile(const QString& imagePath);

}  // namespace isolx
