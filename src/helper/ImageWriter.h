/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2025 Pete Batard (Rufus format.c: WriteDrive)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * DD mode: copy a (possibly compressed) disk image to the device.
 */
#pragma once

#include "Verify.h"

#include <QList>
#include <QString>

namespace isolx {

class BlockDevice;

// With 'digests', the hash of every block written is added to it, for verifyBlocks()
bool writeImage(BlockDevice& dev, const QString& image, const QString& compression, QList<BlockDigest>* digests,
                QString* error);

}  // namespace isolx
