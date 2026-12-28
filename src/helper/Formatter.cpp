/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "Formatter.h"
#include <QDir>
#include <QTemporaryDir>
#include "BlockDevice.h"
#include "Protocol.h"

#include "core/Rules.h"
#include "core/Types.h"
#include "core/Util.h"

#include <QFile>

namespace isolx {

bool formatPartition(const FormatRequest& req, QString* error)
{
	QString tool = findTool(mkfsTool(req.fs));
	if (tool.isEmpty() && isFat(req.fs))
		tool = findTool("mkfs.vfat");
	if (tool.isEmpty()) {
		*error = QStringLiteral("Could not find '%1': install it to create %2 file systems")
			.arg(mkfsTool(req.fs), fsName(req.fs));
		return false;
	}
	const QString label = toValidLabel(req.label, req.fs);
	QStringList argv{ tool };
	switch (req.fs) {
	case FS_FAT16:
	case FS_FAT32:
		argv << "-F" << (req.fs == FS_FAT16 ? "16" : "32");
		if (!label.isEmpty())
			argv << "-n" << label;
		if (req.clusterSize >= req.sectorSize)
			argv << "-s" << QString::number(req.clusterSize / req.sectorSize);
		if (!req.quick)
			argv << "-c";  // check for bad blocks, like a full format
		if (req.startSector >= 0)
			argv << "-h" << QString::number(req.startSector);
		// mkfs.fat refuses whole disks without -I (super floppy)
		if (!QFile::exists("/sys/class/block/" + req.target.section('/', -1) + "/partition"))
			argv << "-I";
		break;
	case FS_NTFS:
		if (req.quick)
			argv << "-Q";
		if (!label.isEmpty())
			argv << "-L" << label;
		if (req.clusterSize)
			argv << "-c" << QString::number(req.clusterSize);
		argv << "-F";  // do not stop on whole disks / unusual geometry
		if (req.startSector >= 0)
			argv << "-p" << QString::number(req.startSector);  // needed by the NTFS boot code
		break;
	case FS_EXFAT:
		if (!label.isEmpty())
			argv << "-L" << label;
		if (req.clusterSize)
			argv << "-c" << QString::number(req.clusterSize);
		if (!req.quick)
			argv << "-f";
		break;
	case FS_EXT2:
	case FS_EXT3:
	case FS_EXT4:
		argv << "-F";
		if (!label.isEmpty())
			argv << "-L" << label;
		if (req.clusterSize >= 1024 && req.clusterSize <= 65536)
			argv << "-b" << QString::number(req.clusterSize);
		if (!req.quick)
			argv << "-E" << "lazy_itable_init=0,lazy_journal_init=0";
		if (!req.populateDir.isEmpty())
			argv << "-d" << req.populateDir;
		break;
	case FS_UDF:
		argv << "--utf8" << "--media-type=hd";  // mkudffs wants the encoding first
		if (!label.isEmpty())
			argv << "--label=" + label;
		argv << QStringLiteral("--blocksize=%1").arg(req.sectorSize);
		break;
	default:
		*error = QStringLiteral("Creating %1 file systems is not supported on Linux").arg(fsName(req.fs));
		return false;
	}
	argv << req.target;
	proto::status(QStringLiteral("Formatting (%1)...").arg(fsName(req.fs)));
	// A full format writes the whole partition, which takes hours on a large hard drive
	return req.quick ? runTool(argv, error) : runTool(argv, error, 0);
}

bool formatPersistence(const QString& target, bool casper, uint32_t sectorSize, bool quick, QString* error)
{
	proto::log(QStringLiteral("Using %1-like method to enable persistence").arg(casper ? "Ubuntu" : "Debian"));
	FormatRequest pr;
	pr.target = target;
	pr.fs = FS_EXT3;
	pr.sectorSize = sectorSize;
	pr.label = casper ? QStringLiteral("casper-rw") : QStringLiteral("persistence");
	pr.quick = quick;
	QTemporaryDir conf(QDir::tempPath() + "/isolx-persist-XXXXXX");
	if (!casper) {
		QFile f(conf.filePath("persistence.conf"));
		if (!conf.isValid() || !f.open(QIODevice::WriteOnly) || f.write("/ union\n") != 8) {
			*error = "Could not create persistence.conf";
			return false;
		}
		f.close();
		pr.populateDir = conf.path();
	}
	if (!formatPartition(pr, error))
		return false;
	if (!casper)
		proto::log("Created 'persistence.conf' file");
	return true;
}

QString mountType(int fs)
{
	switch (fs) {
	case FS_FAT16: case FS_FAT32: return "vfat";
	case FS_NTFS: return "ntfs3";
	case FS_EXFAT: return "exfat";
	case FS_UDF: return "udf";
	case FS_EXT2: return "ext2";
	case FS_EXT3: return "ext3";
	case FS_EXT4: return "ext4";
	default: return QString();
	}
}

QString mountOptions(int fs)
{
	switch (fs) {
	case FS_FAT16: case FS_FAT32: return "utf8,shortname=mixed,errors=remount-ro";
	case FS_EXFAT: return "iocharset=utf8";
	case FS_NTFS: return "iocharset=utf8";
	default: return QString();
	}
}

}  // namespace isolx
