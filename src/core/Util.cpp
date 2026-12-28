/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2025 Pete Batard (Rufus: ToValidLabel, SizeToHumanReadable)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "core/Util.h"
#include "core/Localization.h"
#include "core/Types.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <cmath>

namespace isolx {

QString formatSize(uint64_t size, bool roundForDisplay)
{
	static const char* const suffix[] = { "bytes", "KB", "MB", "GB", "TB", "PB" };
	double hr = (double)size;
	int i = 0;
	while (i < 5 && hr >= 1024.0) {
		hr /= 1024.0;
		i++;
	}
	if (i == 0)
		return QStringLiteral("%1 %2").arg(size).arg(suffix[0]);
	if (roundForDisplay) {
		// Drives are sold in decimal units: a "32 GB" drive is 29.8 GiB. Do as Rufus
		// does and round to the nearest "marketing" size when close enough.
		double dec = (double)size;
		for (int k = 0; k < i; k++)
			dec /= 1000.0;
		double r = std::round(dec);
		if (r >= 1.0 && std::fabs(dec - r) / r < 0.05)
			return QStringLiteral("%1 %2").arg((int)r).arg(suffix[i]);
	}
	return QStringLiteral("%1 %2").arg(hr, 0, 'f', (hr < 10.0) ? 1 : 0).arg(suffix[i]);
}

QString sizeLabel(uint64_t size)
{
	QString s = formatSize(size, true);
	s.remove(' ');
	return s;
}

QString formatDuration(int64_t seconds)
{
	const int64_t s = seconds > 0 ? seconds : 0;
	return QStringLiteral("%1:%2:%3").arg(s / 3600, 2, 10, QLatin1Char('0'))
		.arg(s / 60 % 60, 2, 10, QLatin1Char('0')).arg(s % 60, 2, 10, QLatin1Char('0'));
}

QString clusterLabel(uint32_t bytes)
{
	if (bytes < 1024)
		return QStringLiteral("%1 %2").arg(bytes).arg(lmsg(26, "bytes"));
	return QStringLiteral("%1 %2").arg(bytes / 1024).arg(lmsg(27, "kilobytes"));
}

QString toValidLabel(const QString& label, int fsType)
{
	// Unauthorized characters, from format.c
	static const QString fatUnauthorized = QStringLiteral("*?,;:/\\|+=<>[]\"");
	static const QString toUnderscore = QStringLiteral("\t.");
	QString out;
	if (isFat(fsType)) {
		bool found = false;
		for (QChar c : label) {
			if (fatUnauthorized.contains(c)) {
				found = true;
				continue;
			}
			if (toUnderscore.contains(c))
				c = '_';
			// FAT labels are limited to the OEM code page: replace non-ASCII
			if (c.unicode() > 0x7F)
				c = '_';
			out += c.toUpper();
		}
		if (found)
			out = out.simplified();
		// Rufus: if more than half of the label is underscores, use the size label instead
		if (out.count('_') > out.size() / 2)
			out.clear();
		out.truncate(11);
		// mkfs.fat refuses trailing spaces
		while (out.endsWith(' '))
			out.chop(1);
		return out;
	}
	out = label;
	int max = 32;
	switch (fsType) {
	case FS_EXFAT: max = 15; break;
	case FS_NTFS: max = 32; break;
	case FS_UDF: max = 126; break;
	case FS_EXT2: case FS_EXT3: case FS_EXT4: max = 16; break;
	default: break;
	}
	// ext labels are limited to 16 bytes, not characters
	if (isExt(fsType)) {
		while (out.toUtf8().size() > max)
			out.chop(1);
		return out;
	}
	out.truncate(max);
	return out;
}

QString readTextFile(const QString& path)
{
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly))
		return QString();
	return QString::fromUtf8(f.readAll()).trimmed();
}

QString stateDir()
{
	// QStandardPaths::StateLocation needs Qt 6.7. Relative values must be ignored (XDG)
	QString base = qEnvironmentVariable("XDG_STATE_HOME");
	if (!base.startsWith('/'))
		base = QDir::homePath() + "/.local/state";
	return base + "/isolx";
}

static QString appDir()
{
	if (QCoreApplication::instance())
		return QCoreApplication::applicationDirPath();
	return QFileInfo(QStringLiteral("/proc/self/exe")).canonicalPath();
}

QString findDataFile(const QString& name)
{
	const QStringList candidates = {
		appDir() + "/res/" + name,
		appDir() + "/../res/" + name,
		// Relocatable installs (AppImage, /opt): bin/ and libexec/isolx/ next to share/isolx
		appDir() + "/../share/isolx/" + name,
		appDir() + "/../../share/isolx/" + name,
		QStringLiteral(ISOLX_SOURCE_RES_DIR) + "/" + name,
		QStringLiteral(ISOLX_DATA_INSTALL_DIR) + "/" + name,
	};
	for (const QString& c : candidates)
		if (QFileInfo::exists(c))
			return QFileInfo(c).canonicalFilePath();
	return QString();
}

QString findHelper()
{
	QString local = appDir() + "/isolx-helper";
	if (QFileInfo(local).isExecutable())
		return QFileInfo(local).canonicalFilePath();
	const QString relocated = appDir() + "/../libexec/isolx/isolx-helper";
	if (QFileInfo(relocated).isExecutable())
		return QFileInfo(relocated).canonicalFilePath();
	QString installed = QStringLiteral(ISOLX_HELPER_INSTALL_PATH);
	if (QFileInfo(installed).isExecutable())
		return installed;
	return QString();
}

QString findTool(const QString& name)
{
	QString p = QStandardPaths::findExecutable(name);
	if (!p.isEmpty())
		return p;
	return QStandardPaths::findExecutable(name, { "/usr/sbin", "/sbin", "/usr/local/sbin" });
}

}  // namespace isolx
