/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "BlockDevice.h"
#include "Protocol.h"

#include "core/DeviceManager.h"
#include "core/Util.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QThread>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <scsi/sg.h>
#include <sys/ioctl.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <unistd.h>

namespace isolx {

static QString errnoString(int e)
{
	return QString::fromLocal8Bit(strerror(e));
}

BlockDevice::~BlockDevice()
{
	close();
}

bool BlockDevice::open(const QString& path, QString* error)
{
	return openWith(path, O_RDWR | O_EXCL, error);
}

bool BlockDevice::openReadOnly(const QString& path, QString* error)
{
	return openWith(path, O_RDONLY, error);
}

bool BlockDevice::openWith(const QString& path, int flags, QString* error)
{
	close();
	m_fd = ::open(path.toUtf8().constData(), flags | O_CLOEXEC);
	if (m_fd < 0) {
		int e = errno;
		*error = QStringLiteral("Could not open %1: %2").arg(path, errnoString(e));
		if (e == EBUSY)
			*error += QStringLiteral(" (the device is in use: close any program using it)");
		return false;
	}
	struct stat st;
	fstat(m_fd, &st);
	m_isBlock = S_ISBLK(st.st_mode);
	if (m_isBlock) {
		uint64_t sz = 0;
		int ss = 512;
		if (ioctl(m_fd, BLKGETSIZE64, &sz) < 0 || ioctl(m_fd, BLKSSZGET, &ss) < 0) {
			*error = QStringLiteral("Could not query %1: %2").arg(path, errnoString(errno));
			close();
			return false;
		}
		m_size = sz;
		m_sectorSize = (uint32_t)ss;
	} else {
		m_size = (uint64_t)st.st_size;
		m_sectorSize = 512;
	}
	return true;
}

void BlockDevice::close()
{
	if (m_fd >= 0)
		::close(m_fd);
	m_fd = -1;
}

bool BlockDevice::writeAt(uint64_t offset, const void* data, size_t len, QString* error)
{
	const uint8_t* p = static_cast<const uint8_t*>(data);
	while (len > 0) {
		ssize_t w = pwrite(m_fd, p, len, (off_t)offset);
		if (w < 0) {
			if (errno == EINTR)
				continue;
			*error = QStringLiteral("Write error at offset %1: %2").arg(offset).arg(errnoString(errno));
			return false;
		}
		if (w == 0) {
			*error = QStringLiteral("Short write at offset %1 (device full or removed?)").arg(offset);
			return false;
		}
		p += w;
		len -= (size_t)w;
		offset += (uint64_t)w;
	}
	return true;
}

bool BlockDevice::readAt(uint64_t offset, void* data, size_t len, QString* error)
{
	uint8_t* p = static_cast<uint8_t*>(data);
	while (len > 0) {
		ssize_t r = pread(m_fd, p, len, (off_t)offset);
		if (r < 0) {
			if (errno == EINTR)
				continue;
			*error = QStringLiteral("Read error at offset %1: %2").arg(offset).arg(errnoString(errno));
			return false;
		}
		if (r == 0) {
			*error = QStringLiteral("Unexpected end of device at offset %1").arg(offset);
			return false;
		}
		p += r;
		len -= (size_t)r;
		offset += (uint64_t)r;
	}
	return true;
}

bool BlockDevice::zero(uint64_t offset, uint64_t len, QString* error)
{
	static const QByteArray zeros(1024 * 1024, '\0');
	while (len > 0) {
		size_t n = (size_t)std::min<uint64_t>(len, (uint64_t)zeros.size());
		if (!writeAt(offset, zeros.constData(), n, error))
			return false;
		offset += n;
		len -= n;
	}
	return true;
}

bool BlockDevice::sync(QString* error)
{
	if (fsync(m_fd) < 0) {
		*error = QStringLiteral("Could not flush the device: %1").arg(errnoString(errno));
		return false;
	}
	if (m_isBlock)
		ioctl(m_fd, BLKFLSBUF, 0);
	return true;
}

bool BlockDevice::rereadPartitions(QString* error)
{
	if (!m_isBlock)
		return true;
	fsync(m_fd);
	for (int i = 0; i < 20; i++) {
		if (ioctl(m_fd, BLKRRPART, 0) == 0)
			return true;
		if (errno != EBUSY)
			break;
		// udev may still be probing the device
		QThread::msleep(250);
	}
	*error = QStringLiteral("Could not re-read the partition table: %1").arg(errnoString(errno));
	return false;
}

bool validateTargetDevice(const QString& path, uint64_t expectedSize, QString* kernelName, QString* error)
{
	QFileInfo fi(path);
	const QString canon = fi.canonicalFilePath();
	static const QRegularExpression nameRe("^/dev/([a-zA-Z0-9_\\-]+)$");
	auto m = nameRe.match(canon);
	if (canon.isEmpty() || !m.hasMatch()) {
		*error = QStringLiteral("'%1' is not a valid device").arg(path);
		return false;
	}
	const QString name = m.captured(1);
	struct stat st;
	if (stat(canon.toUtf8().constData(), &st) < 0 || !S_ISBLK(st.st_mode)) {
		*error = QStringLiteral("'%1' is not a block device").arg(canon);
		return false;
	}
	if (!QFileInfo::exists("/sys/block/" + name)) {
		*error = QStringLiteral("'%1' is not a whole disk (it may be a partition)").arg(canon);
		return false;
	}
	if (systemDisks().contains(name)) {
		*error = QStringLiteral("'%1' holds a system file system or swap: refusing to write to it").arg(canon);
		return false;
	}
	DeviceInfo d;
	if (!queryDevice(name, &d)) {
		*error = QStringLiteral("Could not query '%1'").arg(canon);
		return false;
	}
	// Second line of defence after the GUI: only removable media buses
	if (!d.isUsb && !d.isCard) {
		*error = QStringLiteral("'%1' is not a USB or SD/MMC device: refusing to write to it").arg(canon);
		return false;
	}
	if (d.readOnly) {
		*error = QStringLiteral("'%1' is write protected").arg(canon);
		return false;
	}
	if (expectedSize && d.size != expectedSize) {
		*error = QStringLiteral("The size of '%1' changed (%2, expected %3). The device list may be stale: "
			"refresh it and try again.").arg(canon, formatSize(d.size), formatSize(expectedSize));
		return false;
	}
	*kernelName = name;
	return true;
}

namespace {

struct Mount {
	QString source, mountPoint, majmin;
};

QList<Mount> mountsOf(const QString& kernelName)
{
	QList<Mount> out;
	QSet<QString> majmins;
	majmins.insert(readTextFile("/sys/block/" + kernelName + "/dev"));
	const QStringList entries = QDir("/sys/block/" + kernelName).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
	for (const QString& e : entries)
		if (e.startsWith(kernelName))
			majmins.insert(readTextFile("/sys/block/" + kernelName + "/" + e + "/dev"));

	QFile f("/proc/self/mountinfo");
	if (!f.open(QIODevice::ReadOnly))
		return out;
	for (const QByteArray& raw : f.readAll().split('\n')) {
		const QStringList parts = QString::fromUtf8(raw).split(' ');
		int dash = parts.indexOf("-");
		if (parts.size() < 5 || dash < 0 || dash + 2 >= parts.size())
			continue;
		QString mp = parts[4];
		mp.replace("\\040", " ").replace("\\011", "\t").replace("\\134", "\\");
		const QString src = parts[dash + 2];
		const bool match = majmins.contains(parts[2]) ||
			src == "/dev/" + kernelName || (src.startsWith("/dev/" + kernelName) &&
			QFileInfo::exists("/sys/block/" + kernelName + "/" + src.mid(5)));
		if (match)
			out.append({ src, mp, parts[2] });
	}
	return out;
}

}  // namespace

bool unmountAll(const QString& kernelName, QStringList* unmounted, QString* error)
{
	QList<Mount> mounts = mountsOf(kernelName);
	// Deepest first
	std::sort(mounts.begin(), mounts.end(), [](const Mount& a, const Mount& b) {
		return a.mountPoint.size() > b.mountPoint.size();
	});
	for (const Mount& m : mounts) {
		const QByteArray mp = m.mountPoint.toUtf8();
		if (umount2(mp.constData(), 0) == 0) {
			unmounted->append(m.mountPoint);
			continue;
		}
		int e = errno;
		if (e == EBUSY) {
			proto::log(QStringLiteral("Mount point '%1' is busy, using a lazy unmount").arg(m.mountPoint));
			const QStringList users = processesUsing(kernelName);
			if (!users.isEmpty())
				proto::log(QStringLiteral("  Used by: %1").arg(users.join(", ")));
			if (umount2(mp.constData(), MNT_DETACH) == 0) {
				unmounted->append(m.mountPoint);
				continue;
			}
			e = errno;
		}
		*error = QStringLiteral("Could not unmount '%1': %2").arg(m.mountPoint, errnoString(e));
		return false;
	}
	return true;
}

bool ejectDrive(const QString& name, QString* error)
{
	QStringList unmounted;
	if (!unmountAll(name, &unmounted, error))
		return false;
	const int fd = ::open(("/dev/" + name).toUtf8().constData(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0) {
		*error = errnoString(errno);
		return false;
	}
	auto command = [fd](std::initializer_list<unsigned char> bytes) {
		std::vector<unsigned char> cdb(bytes);
		unsigned char sense[32] = {};
		sg_io_hdr_t io = {};
		io.interface_id = 'S';
		io.dxfer_direction = SG_DXFER_NONE;
		io.cmdp = cdb.data();
		io.cmd_len = (unsigned char)cdb.size();
		io.sbp = sense;
		io.mx_sb_len = sizeof(sense);
		io.timeout = 60000;  // ms: the write cache may be large
		if (ioctl(fd, SG_IO, &io) != 0)
			return false;
		return (io.info & SG_INFO_OK_MASK) == SG_INFO_OK;
	};
	ioctl(fd, BLKFLSBUF, 0);
	command({ 0x35, 0, 0, 0, 0, 0, 0, 0, 0, 0 });     // SYNCHRONIZE CACHE, that not every stick knows
	command({ 0x1E, 0, 0, 0, 0, 0 });                 // PREVENT ALLOW MEDIUM REMOVAL: allow
	const bool ok = command({ 0x1B, 0, 0, 0, 2, 0 }); // START STOP UNIT: eject
	const int e = errno;
	::close(fd);
	if (!ok)
		*error = e ? errnoString(e) : QStringLiteral("the drive refused the command");
	return ok;
}

QStringList processesUsing(const QString& kernelName)
{
	QStringList out;
	const QString devPrefix = "/dev/" + kernelName;
	const QStringList pids = QDir("/proc").entryList(QDir::Dirs | QDir::NoDotAndDotDot);
	for (const QString& pid : pids) {
		bool ok = false;
		pid.toInt(&ok);
		if (!ok || pid.toInt() == getpid())
			continue;
		const QString fdDir = "/proc/" + pid + "/fd";
		const QStringList fds = QDir(fdDir).entryList(QDir::Files | QDir::System | QDir::NoDotAndDotDot);
		for (const QString& fd : fds) {
			const QString target = QFileInfo(fdDir + "/" + fd).symLinkTarget();
			if (target == devPrefix || (target.startsWith(devPrefix) && target.size() > devPrefix.size())) {
				out << QStringLiteral("%1 (%2)").arg(readTextFile("/proc/" + pid + "/comm"), pid);
				break;
			}
		}
	}
	return out;
}

bool waitForPartitions(const QString& kernelName, int count, int timeoutMs)
{
	QString udevadm = findTool("udevadm");
	if (!udevadm.isEmpty())
		QProcess::execute(udevadm, { "settle", "--timeout=10" });
	QElapsedTimer t;
	t.start();
	while (t.elapsed() < timeoutMs) {
		bool all = true;
		for (int i = 1; i <= count; i++)
			if (!QFileInfo::exists(partitionPath(kernelName, i)))
				all = false;
		if (all)
			return true;
		QThread::msleep(200);
	}
	return false;
}

bool runTool(const QStringList& argv, QString* error, int timeoutMs)
{
	if (argv.isEmpty() || argv.first().isEmpty()) {
		*error = "Internal error: empty command";
		return false;
	}
	proto::log(QStringLiteral("Running: %1").arg(argv.join(' ')));
	QProcess p;
	p.setProcessChannelMode(QProcess::MergedChannels);
	p.start(argv.first(), argv.mid(1));
	if (!p.waitForStarted(10000)) {
		*error = QStringLiteral("Could not start %1: %2").arg(argv.first(), p.errorString());
		return false;
	}
	QElapsedTimer t;
	t.start();
	QByteArray pending;
	auto flush = [&](bool all) {
		pending += p.readAll();
		int nl;
		while ((nl = pending.indexOf('\n')) >= 0 || (all && !pending.isEmpty())) {
			if (nl < 0)
				nl = pending.size();
			const QString line = QString::fromUtf8(pending.left(nl)).trimmed();
			pending.remove(0, nl + 1);
			if (!line.isEmpty())
				proto::log("  " + line);
		}
	};
	while (!p.waitForFinished(200)) {
		flush(false);
		if (proto::cancelled() || (timeoutMs > 0 && t.elapsed() > timeoutMs)) {
			p.kill();
			p.waitForFinished(5000);
			*error = proto::cancelled() ? QStringLiteral("Cancelled") :
				QStringLiteral("%1 timed out").arg(argv.first());
			return false;
		}
	}
	flush(true);
	if (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0) {
		*error = QStringLiteral("%1 failed (exit code %2)").arg(QFileInfo(argv.first()).fileName()).arg(p.exitCode());
		return false;
	}
	return true;
}

}  // namespace isolx
