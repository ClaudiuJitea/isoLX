/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2012-2026 Pete Batard (Rufus net.c: DownloadSignedFile)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include "core/BootFiles.h"

#include <QString>

class QWidget;

namespace isolx {

// Downloads need.relPath (then its fallbacks) and the matching .sig from the Rufus
// file server, with a progress dialog. The file is kept only if its signature or
// SHA-256 checks out, and is saved in the cache under need.relPath.
// Returns false on failure or cancel; *notFound is set when the server has none of them.
bool downloadBootFile(QWidget* parent, const BootFileNeed& need, QString* localPath, QString* error, bool* notFound);

}  // namespace isolx
