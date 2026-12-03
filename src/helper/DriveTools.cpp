/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2026 Pete Batard (Rufus vhd.c: SaveImage; format.c: bad blocks check)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "DriveTools.h"
#include "BlockDevice.h"
#include "Protocol.h"

#include "core/Util.h"
#include "core/VirtualDisk.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QFileInfo>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <linux/fs.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

namespace isolx {

namespace {

bool allZero(const char* p, size_t len)
{
	size_t i = 0;
	for (; i + 8 <= len; i += 8) {
		uint64_t v;
		memcpy(&v, p + i, 8);
		if (v)
			return false;
	}
	for (; i < len; i++)
		if (p[i])
			return false;
	return true;
}

bool pwriteAll(int fd, const char* p, size_t len, uint64_t off, QString* error)
{
	while (len > 0) {
		const ssize_t w = pwrite(fd, p, len, (off_t)off);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0) {
			*error = QStringLiteral("Could not write the image: %1").arg(strerror(w < 0 ? errno : ENOSPC));
			return false;
		}
		p += w;
		len -= (size_t)w;
		off += (uint64_t)w;
	}
	return true;
}

// Block I/O on the device for the bad blocks check. O_DIRECT, so that reads come
// from the flash and not from the page cache: otherwise a fake drive would pass.
class DeviceIo : public BadBlocksIo {
public:
	DeviceIo(int fd, uint32_t bs) : m_fd(fd), m_bs(bs) {}
	uint64_t readBlocks(uint64_t first, uint64_t count, void* buf) override
	{
		return transfer(first, count, buf, false);
	}
	uint64_t writeBlocks(uint64_t first, uint64_t count, const void* buf) override
	{
		return transfer(first, count, const_cast<void*>(buf), true);
	}
	void flush() override
	{
		fdatasync(m_fd);
		ioctl(m_fd, BLKFLSBUF, 0);
		posix_fadvise(m_fd, 0, 0, POSIX_FADV_DONTNEED);
	}

private:
	// Like Rufus's read_sectors()/write_sectors(): an error means nothing was transferred
	uint64_t transfer(uint64_t first, uint64_t count, void* buf, bool write)
	{
		char* p = static_cast<char*>(buf);
		size_t len = (size_t)(count * m_bs);
		uint64_t off = first * m_bs;
		size_t done = 0;
		while (done < len) {
			const ssize_t r = write ? pwrite(m_fd, p + done, len - done, (off_t)(off + done))
			                        : pread(m_fd, p + done, len - done, (off_t)(off + done));
			if (r < 0 && errno == EINTR)
				continue;
			if (r <= 0)
				return 0;
			done += (size_t)r;
		}
		return done / m_bs;
	}
	int m_fd;
	uint32_t m_bs;
};

}  // namespace

bool fileIsOnDisk(int fd, const QString& kernelName)
{
	struct stat st;
	if (fstat(fd, &st) != 0)
		return false;
	const QString sys = QFileInfo(QStringLiteral("/sys/dev/block/%1:%2").arg(major(st.st_dev)).arg(minor(st.st_dev)))
		.canonicalFilePath();
	return !sys.isEmpty() && (sys.endsWith("/" + kernelName) || sys.contains("/" + kernelName + "/"));
}

bool saveDrive(BlockDevice& dev, int outFd, const QString& format, QString* error)
{
	const uint64_t size = dev.size();
	const bool vhdx = format == "vhdx";
	const size_t chunk = vhdx ? VhdxWriter::kBlockSize : 4 * 1024 * 1024;
	char* buf = nullptr;
	if (posix_memalign(reinterpret_cast<void**>(&buf), 4096, chunk) != 0) {
		*error = "Out of memory";
		return false;
	}
	struct Free { char* p; ~Free() { free(p); } } guard{ buf };

	VhdxWriter writer;
	if (vhdx && !writer.create(outFd, size, dev.sectorSize() == 4096 ? 4096 : 512, error))
		return false;
	if (!vhdx && ftruncate(outFd, 0) != 0) {
		*error = QStringLiteral("Could not truncate the image: %1").arg(strerror(errno));
		return false;
	}
	proto::status(QStringLiteral("Saving to %1 image...").arg(format == "img" ? "raw" : format.toUpper()));
	posix_fadvise(dev.fd(), 0, 0, POSIX_FADV_SEQUENTIAL);
	QElapsedTimer report;
	report.start();
	uint64_t stored = 0;
	for (uint64_t off = 0; off < size; off += chunk) {
		if (proto::cancelled()) {
			*error = "Cancelled";
			return false;
		}
		const size_t n = (size_t)std::min<uint64_t>(chunk, size - off);
		if (!dev.readAt(off, buf, n, error))
			return false;
		if (vhdx) {
			if (!writer.writeBlock(buf, n, error))
				return false;
		} else if (!allZero(buf, n)) {
			// Zero areas stay holes in the file
			if (!pwriteAll(outFd, buf, n, off, error))
				return false;
			stored += n;
		}
		if (report.elapsed() > 250) {
			proto::progressBytes(proto::OP_WRITE_IMAGE, off + n, size, "Saving image");
			report.restart();
		}
	}
	if (vhdx) {
		if (!writer.finish(error))
			return false;
		stored = writer.storedBlocks() * VhdxWriter::kBlockSize;
	} else {
		if (ftruncate(outFd, (off_t)size) != 0) {
			*error = QStringLiteral("Could not set the image size: %1").arg(strerror(errno));
			return false;
		}
		if (format == "vhd") {
			const QByteArray footer = makeVhdFixedFooter(size);
			if (!pwriteAll(outFd, footer.constData(), (size_t)footer.size(), size, error))
				return false;
		}
	}
	proto::status("Flushing buffers...");
	if (fsync(outFd) != 0) {
		*error = QStringLiteral("Could not write the image: %1").arg(strerror(errno));
		return false;
	}
	proto::progressBytes(proto::OP_WRITE_IMAGE, size, size, "Saving image");
	proto::log(QStringLiteral("Saved %1 of %2 (zero areas not stored: %3)")
		.arg(formatSize(stored), formatSize(size), formatSize(size - std::min(stored, size))));
	return true;
}

bool checkBadBlocks(const QString& devicePath, uint64_t size, int type, bool detectFakes, QString* error)
{
	// A separate O_DIRECT descriptor; tmpfs and some file systems (tests) don't support it
	int fd = ::open(devicePath.toUtf8().constData(), O_RDWR | O_DIRECT | O_CLOEXEC);
	if (fd < 0 && errno == EINVAL)
		fd = ::open(devicePath.toUtf8().constData(), O_RDWR | O_DSYNC | O_CLOEXEC);
	if (fd < 0) {
		*error = QStringLiteral("Could not open %1 for the bad blocks check: %2").arg(devicePath, strerror(errno));
		return false;
	}
	struct Close { int fd; ~Close() { ::close(fd); } } guard{ fd };

	BadBlocksOptions o;
	o.type = type;
	o.detectFakes = detectFakes;
	o.cancelled = [] { return proto::cancelled(); };
	o.log = [](const QString& m) { proto::log(m); };
	o.progress = [](double pct, const QString& text) { proto::progress(proto::OP_BADBLOCKS, pct, text); };
	DeviceIo io(fd, o.blockSize);
	while (true) {
		proto::status(QStringLiteral("Checking for bad blocks (%1)...").arg(badBlocksPassesName(type)));
		BadBlocksReport r;
		const QString started = QDateTime::currentDateTime().toString("yyyy.MM.dd HH:mm:ss");
		if (!badBlocks(io, size, o, &r)) {
			proto::log("Bad blocks: Check failed.");
			*error = proto::cancelled() ? QStringLiteral("Cancelled") : QStringLiteral("The bad blocks check failed");
			return false;
		}
		proto::log(QStringLiteral("Bad Blocks: Check completed, %1 bad block%2 found. (%3/%4/%5 errors)")
			.arg(r.bbCount).arg(r.bbCount == 1 ? "" : "s").arg(r.readErrors).arg(r.writeErrors).arg(r.corruptionErrors));
		if (r.bbCount == 0)
			return true;
		const QString summary = QStringLiteral("Check completed: %1 bad block(s) found\n  %2 read error(s)\n"
			"  %3 write error(s)\n  %4 corruption error(s)").arg(r.bbCount).arg(r.readErrors).arg(r.writeErrors)
			.arg(r.corruptionErrors);
		const QString details = QStringLiteral("isoLX bad blocks check started on: %1\n%2\n%3\nisoLX bad blocks check ended on: %4\n")
			.arg(started, r.details.join('\n'), summary, QDateTime::currentDateTime().toString("yyyy.MM.dd HH:mm:ss"));
		const QString a = proto::ask("badblocks", "Bad blocks found", summary, { "abort", "retry", "ignore" }, details);
		if (a == "retry")
			continue;
		if (a == "ignore")
			return true;
		*error = "Cancelled";
		return false;
	}
}

}  // namespace isolx
