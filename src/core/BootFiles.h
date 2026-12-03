/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2026 Pete Batard (Rufus rufus.c: BootCheck, net.c, pki.c)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Boot loader files that do not come with isoLX: Syslinux v5+ versions are not
 * compatible with one another and GRUB's core.img must match the image's modules,
 * so, like Rufus, isoLX downloads the matching ldlinux.sys/.bss or core.img from
 * the Rufus file server and keeps them in a cache. Downloads are accepted only if
 * their RSA signature (made with Rufus's key) verifies, or their SHA-256 is in
 * Rufus's list of known files.
 */
#pragma once

#include "core/Types.h"

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <vector>

namespace isolx {

constexpr const char* kFilesUrl = "https://rufus.ie/files";
constexpr const char* kGrub2EmbeddedVersion = "2.16";   // res/grub2/core.img
constexpr const char* kGrub4dosVersion = "0.4.6a";
constexpr int kRsaSignatureSize = 256;

// Version of the Syslinux files that come with isoLX (res/syslinux/ldlinux_v4|6.sys)
struct SyslinuxVersion {
	uint16_t version = 0;  // major << 8 | minor
	QString str;           // "6.04"
	QString ext;           // "/pre1"
};
// index 0: Syslinux 4, index 1: Syslinux 6
SyslinuxVersion embeddedSyslinux(int index);

// Where downloaded files are kept: $XDG_DATA_HOME/isolx/files (~/.local/share/isolx/files)
QString bootFilesCacheDir();

// Checks of downloaded content
QByteArray sha256(const QByteArray& data);
bool isKnownBootFile(const QByteArray& data);  // SHA-256 is in Rufus's database (db.h)
bool verifyRufusSignature(const QByteArray& data, const QByteArray& signature);

// A file that the selected boot option needs, and how to get it
struct BootFileNeed {
	enum class Kind { SyslinuxSys, SyslinuxBss, SyslinuxC32, Grub2Core, Grub4dosGrldr };
	Kind kind;
	QString name;          // "ldlinux.sys", for messages
	QString relPath;       // path below the cache dir and the server's /files, e.g. "syslinux-6.03/pre20/ldlinux.sys"
	QStringList fallbackRelPaths;  // other server paths to try (shorter GRUB versions, Syslinux without ext)
	QString cachedPath;    // set when a valid copy is already in the cache
};

// What BootCheck() asks before formatting
struct BootFilesPlan {
	enum class OnDecline { UseEmbedded, Abort, Continue };
	std::vector<BootFileNeed> files;  // empty: nothing to download
	QString title;                    // dialog title
	QString question;                 // dialog text (Rufus MSG_114/116/104)
	OnDecline onDecline = OnDecline::UseEmbedded;
	bool allowCancel = true;          // show a Cancel button besides Yes/No
	bool failIsFatal = false;         // abort if the download fails
	QString failNote;                 // log line when the download fails but isn't fatal
};

// Port of the download part of BootCheck(): which files the selected options need.
// Files already in the cache are returned with cachedPath set and need no question.
BootFilesPlan planBootFiles(int bootType, const ImageReport* img, int partitionScheme, int targetSystem);

// Reads a cached file and its .sig, or checks the DB. Returns false if missing or invalid.
bool readCachedBootFile(const QString& path, QByteArray* data = nullptr);

}  // namespace isolx
