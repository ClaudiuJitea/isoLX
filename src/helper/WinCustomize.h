/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2022-2026 Pete Batard (Rufus wue.c: ApplyWindowsCustomization, WimSplitFile;
 *                                    hash.c: UpdateMD5Sum)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Windows media steps that run on the mounted target after the ISO files are copied:
 * the >4 GB install.wim split for FAT32, the Windows User Experience customization
 * (unattend.xml, TPM/Secure Boot bypass, 2023 bootloaders) and the uefi-md5sum media
 * validation. WIM work is done with the wimlib-imagex tool.
 */
#pragma once

#include "core/Types.h"

#include <QByteArray>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>

#include <functional>

namespace isolx {

QString wimlibImagex();  // empty if wimlib-imagex is not installed

// wimlib-imagex split WIM SWM 4094 (Rufus WimSplitFile), with progress
bool splitWim(const QString& wim, const QString& swm, double partSizeMb, uint64_t totalBytes,
              const std::function<void(int)>& onPct, QString* error);

// Split a WIM that lives inside an ISO: the ISO is loop-mounted read only
bool splitWimFromIso(const QString& iso, const QString& isoRelPath, const QString& swm, uint64_t size,
                     const std::function<void(int)>& onPct, QString* error);

// Files of the target that were changed after extraction, relative to its root ("/sources/boot.wim")
struct ModifiedFiles {
	QStringList paths;
	void add(const QString& p) { if (!paths.contains(p)) paths << p; }
};

// Port of ApplyWindowsCustomization() (non Windows To Go part). 'root' is the mounted target.
// For build >= 26000 with the bypass, setup.exe is replaced with Rufus's wrapper (from 'dataDir'
// or the installed data files). The offline registry of boot.wim is not edited: the bypass
// always goes through unattend.xml.
bool applyWindowsCustomization(const QString& root, const ImageReport& img, int flags,
                               const QByteArray& unattendXml, bool validateMd5, ModifiedFiles* modified,
                               QString* error, const QString& dataDir = QString());

// md5sum.txt of the target (UpdateMD5Sum):
// - 'created': digests computed during extraction, written as a new md5sum.txt (validation
//   without an md5sum.txt on the ISO)
// - entries of modified files are recomputed
// - with validation, the uefi-md5sum bootloaders replace efi/boot/boot*.efi (originals renamed
//   to boot*_original.efi) and the "# md5sum_totalbytes" header is set
bool updateMd5Sum(const QString& root, const ImageReport& img, bool validate,
                  const QList<QPair<QString, QByteArray>>& created, const ModifiedFiles& modified,
                  QString* error, const QString& dataDir = QString());

// The MD5 of a file, as 32 lowercase hex characters (empty on error)
QByteArray md5File(const QString& path);

}  // namespace isolx
