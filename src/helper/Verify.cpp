/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "Verify.h"
#include "Protocol.h"

#include "core/Util.h"

#include <QCryptographicHash>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace isolx {

namespace {

constexpr const char* kHint = "The drive may be worn out, or a fake that reports more capacity than it has. "
	"Use \"Check device for bad blocks\" to test it.";

QByteArray hashOf(const char* data, size_t length)
{
	return QCryptographicHash::hash(QByteArray::fromRawData(data, (qsizetype)length), QCryptographicHash::Blake2b_256);
}

}  // namespace

BlockDigest digestBlock(uint64_t offset, const char* data, size_t length)
{
	return { offset, (uint32_t)length, hashOf(data, length) };
}

bool verifyBlocks(const QString& devicePath, const QList<BlockDigest>& digests, QString* error)
{
	proto::status("Verifying...");
	uint64_t total = 0;
	size_t bufSize = 0;
	for (const BlockDigest& d : digests) {
		total += d.length;
		bufSize = std::max<size_t>(bufSize, d.length);
	}
	if (digests.isEmpty())
		return true;
	// O_DIRECT, so that the data comes from the drive. Some file systems (tests) don't support it.
	const QByteArray path = devicePath.toUtf8();
	int fd = ::open(path.constData(), O_RDONLY | O_DIRECT | O_CLOEXEC);
	if (fd < 0 && errno == EINVAL) {
		fd = ::open(path.constData(), O_RDONLY | O_CLOEXEC);
		if (fd >= 0)
			posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
	}
	if (fd < 0) {
		*error = QStringLiteral("Could not open %1 to verify it: %2").arg(devicePath, strerror(errno));
		return false;
	}
	struct Close { int fd; ~Close() { ::close(fd); } } closeGuard{ fd };
	char* buf = nullptr;
	if (posix_memalign(reinterpret_cast<void**>(&buf), 4096, bufSize) != 0) {
		*error = "Out of memory";
		return false;
	}
	struct Free { char* p; ~Free() { free(p); } } freeGuard{ buf };

	uint64_t done = 0;
	QElapsedTimer report;
	report.start();
	for (const BlockDigest& d : digests) {
		size_t got = 0;
		while (got < d.length) {
			if (proto::cancelled()) {
				*error = "Cancelled";
				return false;
			}
			const ssize_t r = pread(fd, buf + got, d.length - got, (off_t)(d.offset + got));
			if (r < 0 && errno == EINTR)
				continue;
			if (r <= 0) {
				*error = QStringLiteral("Verification failed: could not read the drive at offset %1: %2.\n\n%3")
					.arg(d.offset + got).arg(r < 0 ? strerror(errno) : "end of the device", QLatin1String(kHint));
				return false;
			}
			got += (size_t)r;
		}
		if (hashOf(buf, d.length) != d.hash) {
			*error = QStringLiteral("Verification failed: the data at offset %1 (%2 from the start) is not what was "
				"written.\n\n%3").arg(d.offset).arg(formatSize(d.offset), QLatin1String(kHint));
			return false;
		}
		done += d.length;
		if (report.elapsed() > 250) {
			proto::progressBytes(proto::OP_VERIFY, done, total, "Verifying");
			report.restart();
		}
	}
	proto::progressBytes(proto::OP_VERIFY, total, total, "Verifying");
	proto::log(QStringLiteral("Verified %1: the drive holds what was written").arg(formatSize(total)));
	return true;
}

bool verifyFiles(const QString& root, const QHash<QString, QByteArray>& expected, QString* error)
{
	proto::status("Verifying...");
	uint64_t total = 0, done = 0;
	for (auto it = expected.begin(); it != expected.end(); ++it)
		total += (uint64_t)QFileInfo(root + it.key()).size();
	QStringList paths = expected.keys();
	paths.sort();
	QStringList bad;
	QByteArray buf(1024 * 1024, Qt::Uninitialized);
	QElapsedTimer report;
	report.start();
	for (const QString& p : paths) {
		QFile f(root + p);
		QCryptographicHash md5(QCryptographicHash::Md5);
		QString problem;
		if (!f.open(QIODevice::ReadOnly | QIODevice::Unbuffered))
			problem = f.errorString();
		while (problem.isEmpty()) {
			if (proto::cancelled()) {
				*error = "Cancelled";
				return false;
			}
			const qint64 n = f.read(buf.data(), buf.size());
			if (n < 0)
				problem = f.errorString();
			if (n <= 0)
				break;
			md5.addData(QByteArray::fromRawData(buf.constData(), n));
			done += (uint64_t)n;
			if (report.elapsed() > 250) {
				proto::progressBytes(proto::OP_VERIFY, done, total, "Verifying");
				report.restart();
			}
		}
		if (problem.isEmpty() && md5.result().toHex() != expected.value(p))
			problem = "the content is different";
		if (!problem.isEmpty()) {
			proto::log(QStringLiteral("  Verification failed for '%1': %2").arg(p, problem));
			bad << p;
		}
	}
	if (!bad.isEmpty()) {
		*error = QStringLiteral("Verification failed: %1 of %2 files are not what was written, starting with '%3'.\n\n%4")
			.arg(bad.size()).arg(paths.size()).arg(bad.first(), QLatin1String(kHint));
		return false;
	}
	proto::progressBytes(proto::OP_VERIFY, total, total, "Verifying");
	proto::log(QStringLiteral("Verified %1 files (%2): the drive holds what was written").arg(paths.size()).arg(formatSize(total)));
	return true;
}

}  // namespace isolx
