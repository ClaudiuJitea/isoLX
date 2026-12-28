/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <QString>
#include <QStringList>
#include <cstdint>

namespace isolx {

// "32 GB", "512 MB" ... Rufus style (binary units, labelled as KB/MB/GB/TB)
QString formatSize(uint64_t size, bool roundForDisplay = false);
// Proposed label from drive size, e.g. "32GB" (Rufus: SelectedDrive.proposed_label)
QString sizeLabel(uint64_t size);
// "01:02:03"; the hours go past 24 (a bad blocks check can take days)
QString formatDuration(int64_t seconds);
// Cluster size label: "4096 bytes", "32 kilobytes"
QString clusterLabel(uint32_t bytes);
// Port of format.c ToValidLabel(): sanitize a label for the target file system
QString toValidLabel(const QString& label, int fsType);
// Read a whole small text file (sysfs/procfs), trimmed. Empty on error.
QString readTextFile(const QString& path);
// $XDG_STATE_HOME/isolx, for the saved logs and the bad blocks reports. Not created.
QString stateDir();
// Path to a data file (uefi-ntfs.img ...): next to the binary in dev builds, else install dir
QString findDataFile(const QString& name);
// Path to isolx-helper: next to the GUI binary in dev builds, else libexec
QString findHelper();
// Find an executable in PATH, /sbin, /usr/sbin
QString findTool(const QString& name);

}  // namespace isolx
