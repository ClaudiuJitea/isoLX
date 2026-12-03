/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2026 Pete Batard (Rufus vhd.c: SaveImage; format.c: bad blocks check)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Operations on a whole drive that are not formatting: save it to an image,
 * check it for bad blocks.
 */
#pragma once

#include "core/BadBlocks.h"

#include <QString>

namespace isolx {

class BlockDevice;

// Saves the drive into outFd, a new regular file. format: "img", "vhd" or "vhdx".
// Zero areas are left as holes (img, vhd) or not stored (vhdx).
bool saveDrive(BlockDevice& dev, int outFd, const QString& format, QString* error);

// True if the file is stored on the disk 'kernelName' (sdb) or one of its partitions
bool fileIsOnDisk(int fd, const QString& kernelName);

// Bad blocks check of the whole device with O_DIRECT, as Rufus does it in FormatThread,
// including the Abort/Retry/Ignore question when bad blocks are found.
// Returns false (with *error) on failure or abort.
bool checkBadBlocks(const QString& devicePath, uint64_t size, int type, bool detectFakes, QString* error);

}  // namespace isolx
