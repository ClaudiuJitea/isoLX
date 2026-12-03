/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2012-2025 Pete Batard (Rufus parser.c parse_update())
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "UpdateInfo.h"

#include <QStringList>

#ifndef ISOLX_UPDATE_URL
#define ISOLX_UPDATE_URL ""
#endif

namespace isolx {

QString UpdateInfo::versionString() const
{
	return QStringLiteral("%1.%2.%3").arg(version[0]).arg(version[1]).arg(version[2]);
}

namespace {

// get_sanitized_token_data_buffer(): the value of the first "token = value" line,
// with the continuation lines Rufus allows for release notes ("\" at the end of a line)
QString tokenValue(const QStringList& lines, const QString& token)
{
	for (int i = 0; i < lines.size(); i++) {
		const QString l = lines[i].trimmed();
		if (!l.startsWith(token, Qt::CaseInsensitive))
			continue;
		QString rest = l.mid(token.size()).trimmed();
		if (!rest.startsWith('='))
			continue;
		QString v = rest.mid(1).trimmed();
		while (v.endsWith('\\') && i + 1 < lines.size()) {
			v.chop(1);
			v += '\n' + lines[++i].trimmed();
		}
		return v;
	}
	return {};
}

}  // namespace

bool parseUpdateFile(const QByteArray& data, const QString& arch, UpdateInfo* out)
{
	*out = UpdateInfo();
	if (data.size() < 2 || data.size() > 64 * 1024)
		return false;
	// Rufus's sanitization: printable ASCII only, everything else becomes a blank
	QByteArray clean = data;
	for (char& c : clean) {
		const unsigned char u = (unsigned char)c;
		if (u != '\n' && u != '\r' && (u < 0x20 || u > 0x7e))
			c = ' ';
	}
	const QStringList lines = QString::fromLatin1(clean).remove('\r').split('\n');
	const QString v = tokenValue(lines, "version");
	const QStringList parts = v.split('.');
	for (int i = 0; i < 3 && i < parts.size(); i++)
		out->version[i] = parts[i].trimmed().toInt();
	out->downloadUrl = tokenValue(lines, "download_url_" + arch.toLower());
	if (out->downloadUrl.isEmpty())
		out->downloadUrl = tokenValue(lines, "download_url");
	// Only web links are opened
	if (!out->downloadUrl.startsWith("https://") && !out->downloadUrl.startsWith("http://"))
		out->downloadUrl.clear();
	out->releaseNotes = tokenValue(lines, "release_notes");
	return out->isValid();
}

int compareVersions(const QString& a, const QString& b)
{
	const QStringList x = a.split('.'), y = b.split('.');
	for (int i = 0; i < 3; i++) {
		const int p = i < x.size() ? x[i].toInt() : 0, q = i < y.size() ? y[i].toInt() : 0;
		if (p != q)
			return p < q ? -1 : 1;
	}
	return 0;
}

bool isNewer(const UpdateInfo& u, const QString& current)
{
	return u.isValid() && compareVersions(u.versionString(), current) > 0;
}

bool updateCheckDue(int intervalSecs, const QDateTime& lastCheck, const QDateTime& now)
{
	if (intervalSecs <= 0)
		return false;
	return !lastCheck.isValid() || lastCheck.secsTo(now) >= intervalSecs || lastCheck > now;
}

QString defaultUpdateUrl()
{
	return QStringLiteral(ISOLX_UPDATE_URL);
}

}  // namespace isolx
