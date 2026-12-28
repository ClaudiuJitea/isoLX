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
#include <QDir>
#include <QList>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>

#include <functional>

namespace isolx {

QString wimlibImagex();  // empty if wimlib-imagex is not installed
// Runs wimlib-imagex, logging its messages and turning its "(NN%)" into onPct(). With
// 'progressLines', only the lines that start with it count: some commands have several phases.
bool runWimlib(const QStringList& args, const QByteArray& input, const std::function<void(int)>& onPct, QString* error,
               const QString& progressLines = QString());

// 'rel' under 'root', matching the existing components without regard to case: Windows media
// list "EFI/Boot/bootx64.efi" or "efi/boot/BOOTX64.EFI", and ntfs3/exFAT mounts may be
// case sensitive. Components that don't exist are kept as given.
QString ciPath(const QString& root, const QString& rel);
bool copyFileOver(const QString& src, const QString& dst, QString* error);

// An ISO mounted read only, for the tools that need its files
class IsoMount {
public:
	IsoMount() : m_dir(QDir::tempPath() + "/isolx-iso-XXXXXX") {}
	~IsoMount();
	bool mount(const QString& iso, QString* error);
	QString path(const QString& rel) const;

private:
	QTemporaryDir m_dir;
	bool m_mounted = false;
};

// wimlib-imagex split WIM SWM 4094 (Rufus WimSplitFile), with progress
bool splitWim(const QString& wim, const QString& swm, double partSizeMb, uint64_t totalBytes,
              const std::function<void(int)>& onPct, QString* error);

// Split a WIM that lives inside an ISO: the ISO is loop-mounted read only
bool splitWimFromIso(const QString& iso, const QString& isoRelPath, const QString& swm, uint64_t size,
                     const std::function<void(int)>& onPct, QString* error);

// Reads the parts back, and compares them with the checksums they hold
bool verifySplitWim(const QString& swm, QString* error);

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
