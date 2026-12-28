// SPDX-License-Identifier: GPL-3.0-or-later
//
// Small images for the tests, made with genisoimage (or mkisofs) and wimlib-imagex
#pragma once

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

namespace testimages {

inline bool put(const QString& path, const QByteArray& data)
{
	QDir().mkpath(QFileInfo(path).path());
	QFile f(path);
	return f.open(QIODevice::WriteOnly) && f.write(data) == data.size();
}

inline QByteArray get(const QString& path)
{
	QFile f(path);
	return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("<no file>");
}

inline QString isoTool()
{
	const QString g = QStandardPaths::findExecutable("genisoimage");
	return g.isEmpty() ? QStandardPaths::findExecutable("mkisofs") : g;
}

inline bool run(const QString& program, const QStringList& args)
{
	QProcess p;
	p.start(program, args);
	return p.waitForFinished(60000) && p.exitStatus() == QProcess::NormalExit && p.exitCode() == 0;
}

inline bool makeIso(const QString& dir, const QString& iso, const QStringList& more = {})
{
	return run(isoTool(), QStringList{ "-quiet", "-R", "-J", "-V", "TEST_LIVE" } + more + QStringList{ "-o", iso, dir });
}

// Boots with UEFI, as far as the scanner is concerned
inline bool makeLiveIso(const QString& work, const QString& iso)
{
	const QString d = work + "/live";
	return put(d + "/efi/boot/bootx64.efi", QByteArray(4096, 'E')) && put(d + "/readme.txt", "hello\n") &&
		put(d + "/data/big.bin", QByteArray(3 * 1024 * 1024 + 5, 'D')) && makeIso(d, iso);
}

// Looks like Windows 11 setup media with two editions
inline bool makeWindowsIso(const QString& work, const QString& iso, int build = 26100)
{
	const QString d = work + "/windows", wim = d + "/sources/install.wim", tool = QStandardPaths::findExecutable("wimlib-imagex");
	if (tool.isEmpty() || !put(work + "/files/Windows/notepad.exe", QByteArray(5000, 'N')) || !put(d + "/bootmgr", "BOOTMGR") ||
	    !put(d + "/bootmgr.efi", "EFI") || !put(d + "/efi/boot/bootx64.efi", QByteArray(4096, 'E')) || !put(d + "/sources/x", "x"))
		return false;
	QFile::remove(wim);
	int i = 0;
	for (const char* edition : { "Home", "Pro" }) {
		const QString name = QStringLiteral("Windows 11 %1").arg(QLatin1String(edition));
		if (!run(tool, { i ? "append" : "capture", work + "/files", wim, name }) ||
		    !run(tool, { "info", wim, QString::number(++i), "--image-property", "WINDOWS/VERSION/MAJOR=10", "--image-property",
		                 "WINDOWS/VERSION/MINOR=0", "--image-property", QStringLiteral("WINDOWS/VERSION/BUILD=%1").arg(build),
		                 "--image-property", "WINDOWS/ARCH=9", "--image-property", "WINDOWS/EDITIONID=Edition" + QString::number(i),
		                 "--image-property", "DISPLAYNAME=" + name }))
			return false;
	}
	return makeIso(d, iso);
}

}  // namespace testimages
