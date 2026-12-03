/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2025 Pete Batard (Rufus format.c: FormatThread)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include "BootRecords.h"
#include "core/Job.h"

namespace isolx {

// Runs a job from start to end. Reports through the protocol; returns false with *error set.
bool runJob(const Job& job, const BootFilesData& files, QString* error);
// Job::Mode::SaveImage: outFd is the new image file, opened as the invoking user
bool runSave(const Job& job, int outFd, QString* error);

}  // namespace isolx
