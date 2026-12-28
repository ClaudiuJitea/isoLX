/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "core/Checksum.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QStringList>

namespace isolx {

namespace {

constexpr qint64 kMaxChecksumFile = 1024 * 1024;

int typeFromLength(qsizetype hexDigits)
{
	switch (hexDigits) {
	case 32: return HASH_MD5;
	case 40: return HASH_SHA1;
	case 64: return HASH_SHA256;
	case 128: return HASH_SHA512;
	default: return -1;
	}
}

// 'name' as a whole word: "debian.iso" is not in "old-debian.iso" nor in "debian.iso.zsync"
bool mentions(const QString& line, const QString& name)
{
	const QRegularExpression re(QStringLiteral("(^|[\\s*(/\\\\\"'])%1($|[\\s)\"'])").arg(QRegularExpression::escape(name)));
	return re.match(line).hasMatch();
}

}  // namespace

const char* hashName(int type)
{
	static const char* const names[HASH_COUNT] = { "MD5", "SHA-1", "SHA-256", "SHA-512" };
	return type >= 0 && type < HASH_COUNT ? names[type] : "";
}

ExpectedHash parseExpectedHash(const QString& text, const QString& fileName, bool requireName)
{
	static const QRegularExpression hexRe(QStringLiteral("(?<![0-9A-Za-z])([0-9a-fA-F]{32,128})(?![0-9A-Za-z])"));
	ExpectedHash named, any;
	int anyCount = 0;
	const QStringList lines = text.split('\n');
	for (const QString& line : lines) {
		auto it = hexRe.globalMatch(line);
		while (it.hasNext()) {
			const QString hex = it.next().captured(1);
			const int type = typeFromLength(hex.size());
			if (type < 0)
				continue;
			const ExpectedHash h{ type, hex.toLower(), QString() };
			if (!fileName.isEmpty() && mentions(line, fileName) && type > named.type)
				named = h;
			any = h;
			anyCount++;
		}
	}
	if (named.isValid())
		return named;
	return !requireName && anyCount == 1 ? any : ExpectedHash();
}

ExpectedHash findChecksumFile(const QString& imagePath)
{
	const QFileInfo image(imagePath);
	const QString name = image.fileName();
	ExpectedHash best;
	auto consider = [&](const QString& path, bool requireName) {
		QFile f(path);
		if (f.size() > kMaxChecksumFile || !f.open(QIODevice::ReadOnly))
			return;
		ExpectedHash h = parseExpectedHash(QString::fromUtf8(f.readAll()), name, requireName);
		if (h.type > best.type) {
			h.source = QFileInfo(path).fileName();
			best = h;
		}
	};
	const QFileInfoList files = image.dir().entryInfoList(QDir::Files | QDir::Readable, QDir::Name);
	static const QRegularExpression listRe(
		QStringLiteral("^((md5|sha1|sha256|sha512)sums?(\\.txt)?|checksums?(\\.txt)?|.*-CHECKSUM)$"),
		QRegularExpression::CaseInsensitiveOption);
	static const QRegularExpression ownRe(QStringLiteral("^\\.(md5|sha1|sha256|sha512)(sum)?(\\.txt)?$"),
		QRegularExpression::CaseInsensitiveOption);
	for (const QFileInfo& fi : files) {
		const QString n = fi.fileName();
		// image.iso.sha256 is about that image only, a SHA256SUMS lists many
		if (n.startsWith(name) && ownRe.match(n.mid(name.size())).hasMatch())
			consider(fi.filePath(), false);
		else if (listRe.match(n).hasMatch())
			consider(fi.filePath(), true);
	}
	return best;
}

}  // namespace isolx
