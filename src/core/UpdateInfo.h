/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2012-2025 Pete Batard (Rufus parser.c parse_update(), net.c CheckForUpdates())
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The update check reads a Rufus-style version file:
 *   version = 1.2.0
 *   download_url = https://.../isoLX-1.2.0-x86_64.AppImage
 *   download_url_x86_64 = ...        (optional, preferred for the running architecture)
 *   release_notes = ...
 * isoLX only tells the user and opens the download page: it never downloads or runs an update.
 */
#pragma once

#include <QDateTime>
#include <QString>

namespace isolx {

struct UpdateInfo {
	int version[3] = { 0, 0, 0 };
	QString downloadUrl;
	QString releaseNotes;
	bool isValid() const { return version[0] || version[1] || version[2]; }
	QString versionString() const;
};

// Rufus's parse_update(): sanitized "key = value" data. Returns false if no version is found.
bool parseUpdateFile(const QByteArray& data, const QString& arch, UpdateInfo* out);
// <0, 0, >0 like strcmp, for "1.2.3" strings
int compareVersions(const QString& a, const QString& b);
bool isNewer(const UpdateInfo& u, const QString& current);

// Rufus's update policy: the interval between checks, in seconds (0 = disabled)
enum UpdateInterval : int {
	UPDATE_DISABLED = 0,
	UPDATE_DAILY = 86400,
	UPDATE_WEEKLY = 604800,
	UPDATE_MONTHLY = 2629800,
};
// Is a check due? Rufus checks at most once per interval
bool updateCheckDue(int intervalSecs, const QDateTime& lastCheck, const QDateTime& now);

// The version file URL: the setting, else the one built in (ISOLX_UPDATE_URL, may be empty)
QString defaultUpdateUrl();

}  // namespace isolx
