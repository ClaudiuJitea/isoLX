/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2025 Pete Batard (Rufus format.c: WriteDrive)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "ImageWriter.h"
#include "BlockDevice.h"
#include "Protocol.h"

#include "core/ImageScanner.h"
#include "core/Util.h"
#include "core/VirtualDisk.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>

#include <unistd.h>

namespace isolx {

namespace {

constexpr size_t kBufSize = 4 * 1024 * 1024;
constexpr uint64_t kSyncEvery = 64 * 1024 * 1024;  // keep progress honest: don't let the page cache fill up

// How far a decompressor has read its input: /proc/<pid>/fdinfo/<fd> "pos:" of the image
uint64_t inputPosition(qint64 pid, const QString& image)
{
	const QString fdDir = QStringLiteral("/proc/%1/fd").arg(pid);
	const QString canon = QFileInfo(image).canonicalFilePath();
	const QStringList fds = QDir(fdDir).entryList(QDir::Files | QDir::System | QDir::NoDotAndDotDot);
	for (const QString& fd : fds) {
		if (QFileInfo(fdDir + "/" + fd).symLinkTarget() != canon)
			continue;
		QFile info(QStringLiteral("/proc/%1/fdinfo/%2").arg(pid).arg(fd));
		if (!info.open(QIODevice::ReadOnly))
			return 0;
		for (const QByteArray& l : info.readAll().split('\n'))
			if (l.startsWith("pos:"))
				return l.mid(4).trimmed().toULongLong();
	}
	return 0;
}

}  // namespace

bool writeImage(BlockDevice& dev, const QString& image, const QString& compression, QList<BlockDigest>* digests,
                QString* error)
{
	uint64_t imageSize = (uint64_t)QFileInfo(image).size();
	QFile file;
	VirtualDiskReader vd;
	bool virtualDisk = false;
	uint64_t vdPos = 0;
	QProcess decomp;
	const bool compressed = !compression.isEmpty();

	if (compressed) {
		const QStringList cmd = decompressorCommand(compression, image);
		if (cmd.isEmpty()) {
			*error = QStringLiteral("No decompressor available for '%1' images").arg(compression);
			return false;
		}
		proto::log(QStringLiteral("Decompressing with: %1").arg(cmd.join(' ')));
		decomp.setProcessChannelMode(QProcess::SeparateChannels);
		decomp.start(cmd.first(), cmd.mid(1));
		if (!decomp.waitForStarted(10000)) {
			*error = QStringLiteral("Could not start %1: %2").arg(cmd.first(), decomp.errorString());
			return false;
		}
	} else if (QString vdErr; vd.open(image, &vdErr) || !vdErr.isEmpty()) {
		// VHD/VHDX: write the disk they contain
		if (!vdErr.isEmpty()) {
			*error = vdErr;
			return false;
		}
		virtualDisk = true;
		imageSize = vd.size();
		proto::log(QStringLiteral("Image is a %1 of %2").arg(vd.typeName(), formatSize(imageSize)));
		if (imageSize > dev.size()) {
			*error = QStringLiteral("The virtual disk (%1) is larger than the device (%2)")
				.arg(formatSize(imageSize), formatSize(dev.size()));
			return false;
		}
	} else {
		file.setFileName(image);
		if (!file.open(QIODevice::ReadOnly)) {
			*error = QStringLiteral("Could not open image: %1").arg(file.errorString());
			return false;
		}
		if (imageSize > dev.size()) {
			*error = QStringLiteral("The image (%1) is larger than the device (%2)")
				.arg(formatSize(imageSize), formatSize(dev.size()));
			return false;
		}
	}

	proto::status("Writing image...");
	QByteArray buf(kBufSize, '\0');
	uint64_t written = 0, sinceSync = 0;
	QElapsedTimer report;
	report.start();
	while (true) {
		if (proto::cancelled()) {
			if (compressed)
				decomp.kill();
			*error = "Cancelled";
			return false;
		}
		qint64 n = 0;
		if (compressed) {
			// Fill the buffer as much as possible so that writes stay large and aligned
			while (n < (qint64)kBufSize) {
				qint64 r = decomp.read(buf.data() + n, (qint64)kBufSize - n);
				if (r > 0) {
					n += r;
					continue;
				}
				if (decomp.state() == QProcess::NotRunning && decomp.bytesAvailable() == 0)
					break;
				if (!decomp.waitForReadyRead(1000) && decomp.state() == QProcess::NotRunning &&
				    decomp.bytesAvailable() == 0)
					break;
				if (proto::cancelled())
					break;
			}
		} else if (virtualDisk) {
			n = (qint64)std::min<uint64_t>(kBufSize, imageSize - vdPos);
			if (n > 0 && !vd.read(vdPos, buf.data(), (size_t)n, error))
				return false;
			vdPos += (uint64_t)n;
		} else {
			n = file.read(buf.data(), (qint64)kBufSize);
			if (n < 0) {
				*error = QStringLiteral("Read error: %1").arg(file.errorString());
				return false;
			}
		}
		if (n == 0)
			break;
		if (written + (uint64_t)n > dev.size()) {
			if (compressed)
				decomp.kill();
			*error = QStringLiteral("The uncompressed image is larger than the device (%1)").arg(formatSize(dev.size()));
			return false;
		}
		// Pad the last block to the sector size
		size_t len = (size_t)n;
		if (len % dev.sectorSize()) {
			size_t padded = ((len / dev.sectorSize()) + 1) * dev.sectorSize();
			memset(buf.data() + len, 0, padded - len);
			len = padded;
		}
		if (!dev.writeAt(written, buf.constData(), len, error))
			return false;
		if (digests)
			digests->append(digestBlock(written, buf.constData(), len));
		written += (uint64_t)n;
		sinceSync += (uint64_t)n;
		if (sinceSync >= kSyncEvery) {
			fdatasync(dev.fd());
			sinceSync = 0;
		}
		if (report.elapsed() > 250) {
			if (compressed)
				proto::progressBytes(proto::OP_WRITE_IMAGE, inputPosition(decomp.processId(), image), imageSize,
					QStringLiteral("Writing image: %1 written").arg(formatSize(written)));
			else
				proto::progressBytes(proto::OP_WRITE_IMAGE, written, imageSize, "Writing image");
			report.restart();
		}
	}
	if (compressed) {
		decomp.waitForFinished(30000);
		if (decomp.exitStatus() != QProcess::NormalExit || decomp.exitCode() != 0) {
			const QString err = QString::fromUtf8(decomp.readAllStandardError()).trimmed();
			*error = QStringLiteral("Decompression failed%1").arg(err.isEmpty() ? QString() : ": " + err);
			return false;
		}
	}
	proto::status("Flushing buffers...");
	if (!dev.sync(error))
		return false;
	proto::progressBytes(proto::OP_WRITE_IMAGE, imageSize, imageSize, "Writing image: done");
	proto::log(QStringLiteral("Wrote %1 to the device").arg(formatSize(written)));
	return true;
}

}  // namespace isolx
