/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "core/DeviceManager.h"
#include "core/Log.h"
#include "core/Types.h"
#include "core/Util.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSocketNotifier>
#include <QTextStream>

#include <linux/netlink.h>
#include <cerrno>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

namespace isolx {

namespace {

// Decode udev's "\x20" escapes (ID_FS_LABEL_ENC, ID_MODEL_ENC)
QString decodeUdevEnc(const QString& s)
{
	QByteArray out;
	QByteArray in = s.toUtf8();
	for (int i = 0; i < in.size(); i++) {
		if (in[i] == '\\' && i + 3 < in.size() && in[i + 1] == 'x') {
			bool ok = false;
			int v = in.mid(i + 2, 2).toInt(&ok, 16);
			if (ok) {
				out.append((char)v);
				i += 3;
				continue;
			}
		}
		out.append(in[i]);
	}
	return QString::fromUtf8(out).trimmed();
}

// Properties from udev's database (/run/udev/data/b<major>:<minor>), readable by users
QHash<QString, QString> udevProperties(const QString& sysBlockPath)
{
	QHash<QString, QString> props;
	QString majmin = readTextFile(sysBlockPath + "/dev");
	if (majmin.isEmpty())
		return props;
	QFile f("/run/udev/data/b" + majmin);
	if (!f.open(QIODevice::ReadOnly))
		return props;
	const QList<QByteArray> lines = f.readAll().split('\n');
	for (const QByteArray& l : lines) {
		if (!l.startsWith("E:"))
			continue;
		int eq = l.indexOf('=');
		if (eq < 0)
			continue;
		props.insert(QString::fromUtf8(l.mid(2, eq - 2)), QString::fromUtf8(l.mid(eq + 1)));
	}
	return props;
}

QString udevString(const QHash<QString, QString>& p, const char* enc, const char* plain)
{
	if (p.contains(enc))
		return decodeUdevEnc(p.value(enc));
	return p.value(plain).replace('_', ' ').trimmed();
}

// mountinfo escapes spaces etc. as octal: "\040"
QString unescapeMount(const QString& s)
{
	QString out;
	for (int i = 0; i < s.size(); i++) {
		if (s[i] == '\\' && i + 3 < s.size()) {
			bool ok = false;
			int v = s.mid(i + 1, 3).toInt(&ok, 8);
			if (ok) {
				out += QChar(v);
				i += 3;
				continue;
			}
		}
		out += s[i];
	}
	return out;
}

struct MountEntry {
	QString majmin;
	QString mountPoint;
	QString source;
};

QList<MountEntry> readMounts()
{
	QList<MountEntry> list;
	QFile f("/proc/self/mountinfo");
	if (!f.open(QIODevice::ReadOnly))
		return list;
	const QList<QByteArray> lines = f.readAll().split('\n');
	for (const QByteArray& raw : lines) {
		const QStringList parts = QString::fromUtf8(raw).split(' ');
		int dash = parts.indexOf("-");
		if (parts.size() < 5 || dash < 0 || dash + 2 >= parts.size())
			continue;
		list.append({ parts[2], unescapeMount(parts[4]), unescapeMount(parts[dash + 2]) });
	}
	return list;
}

// Kernel name of a block device node ("/dev/mapper/root" -> "dm-0")
QString kernelName(const QString& devPath)
{
	QFileInfo fi(devPath);
	if (!fi.exists())
		return QString();
	return QFileInfo(fi.canonicalFilePath()).fileName();
}

// Whole disks behind a block device, following partitions and device-mapper/md slaves
void baseDisks(const QString& name, QSet<QString>& out, int depth = 0)
{
	if (name.isEmpty() || depth > 16)
		return;
	const QString sys = "/sys/class/block/" + name;
	if (!QFileInfo::exists(sys))
		return;
	const QStringList slaves = QDir(sys + "/slaves").entryList(QDir::Dirs | QDir::NoDotAndDotDot);
	if (!slaves.isEmpty()) {
		for (const QString& s : slaves)
			baseDisks(s, out, depth + 1);
		return;
	}
	if (QFileInfo::exists(sys + "/partition")) {
		// /sys/class/block/sda1 -> .../block/sda/sda1, the parent is the disk
		QString parent = QFileInfo(QFileInfo(sys).canonicalFilePath()).dir().dirName();
		baseDisks(parent, out, depth + 1);
		return;
	}
	out.insert(name);
}

bool isUserMount(const QString& mp)
{
	return mp.startsWith("/media/") || mp.startsWith("/run/media/") || mp.startsWith("/mnt/") ||
	       mp == "/mnt" || mp.startsWith("/run/user/");
}

// Walk up from a sysfs device path until a directory that holds the given file
QString findUp(QString path, const QString& file, int maxLevels = 12)
{
	for (int i = 0; i < maxLevels && path.size() > 5; i++) {
		if (QFileInfo::exists(path + "/" + file))
			return path;
		path = QFileInfo(path).path();
	}
	return QString();
}

// Port (simplified) of the Rufus HDD vs UFD heuristic (hdd_vs_ufd.h). Positive: HDD.
int hddScore(const DeviceInfo& d, const QString& usbDriver)
{
	int score = 0;
	if (d.removable)
		score -= 10;
	if (usbDriver == "uas")  // USB Attached SCSI: mostly SSD/HDD enclosures
		score += 10;
	if (d.size > 512 * GB)
		score += 10;
	else if (d.size > 128 * GB)
		score += 3;
	else if (d.size < 64 * GB)
		score -= 5;
	static const char* const hddWords[] = { "SSD", "HDD", "Portable", "Expansion", "Elements",
		"Passport", "My Book", "Backup", "Ext HDD", "External", "NVMe", "SATA", "Enclosure" };
	const QString vm = d.vendor + " " + d.model;
	for (const char* w : hddWords)
		if (vm.contains(QLatin1String(w), Qt::CaseInsensitive))
			score += 10;
	static const char* const ufdWords[] = { "Flash", "DataTraveler", "Cruzer", "Ultra", "JumpDrive",
		"Pen", "Stick", "Card", "Reader", "SD/MMC", "Micro SD" };
	for (const char* w : ufdWords)
		if (vm.contains(QLatin1String(w), Qt::CaseInsensitive))
			score -= 10;
	return score;
}

}  // namespace

QString partitionPath(const QString& diskName, int number)
{
	const bool needP = !diskName.isEmpty() && diskName.back().isDigit();
	return QStringLiteral("/dev/%1%2%3").arg(diskName, needP ? "p" : "").arg(number);
}

QSet<QString> systemDisks()
{
	QSet<QString> disks;
	for (const MountEntry& m : readMounts()) {
		if (!m.source.startsWith("/dev/") || isUserMount(m.mountPoint))
			continue;
		baseDisks(kernelName(m.source), disks);
	}
	// Swap partitions and swap files' disks
	QFile f("/proc/swaps");
	if (f.open(QIODevice::ReadOnly)) {
		const QList<QByteArray> lines = f.readAll().split('\n');
		for (int i = 1; i < lines.size(); i++) {
			QString src = QString::fromUtf8(lines[i]).section(' ', 0, 0, QString::SectionSkipEmpty);
			if (src.startsWith("/dev/"))
				baseDisks(kernelName(src), disks);
		}
	}
	return disks;
}

QSet<QString> disksOfFile(const QString& path)
{
	QSet<QString> disks;
	struct stat st;
	if (stat(QFile::encodeName(path).constData(), &st) != 0)
		return disks;
	const QString majmin = QStringLiteral("%1:%2").arg(major(st.st_dev)).arg(minor(st.st_dev));
	const QString sys = QFileInfo("/sys/dev/block/" + majmin).canonicalFilePath();
	if (!sys.isEmpty()) {
		baseDisks(QFileInfo(sys).fileName(), disks);
		return disks;
	}
	// btrfs and others have an anonymous device number: go by the source of the mount
	for (const MountEntry& m : readMounts())
		if (m.majmin == majmin && m.source.startsWith("/dev/"))
			baseDisks(kernelName(m.source), disks);
	return disks;
}

bool isMmcHardwareArea(const QString& name)
{
	static const QRegularExpression re(QStringLiteral("^mmcblk\\d+(boot\\d+|rpmb|gp\\d+)$"));
	return re.match(name).hasMatch();
}

bool queryDevice(const QString& name, DeviceInfo* out)
{
	const QString sys = "/sys/block/" + name;
	if (!QFileInfo::exists(sys + "/size"))
		return false;
	DeviceInfo d;
	d.name = name;
	d.devPath = "/dev/" + name;
	d.size = readTextFile(sys + "/size").toULongLong() * 512ULL;
	d.sectorSize = readTextFile(sys + "/queue/logical_block_size").toUInt();
	if (d.sectorSize == 0)
		d.sectorSize = 512;
	d.removable = readTextFile(sys + "/removable") == "1";
	d.readOnly = readTextFile(sys + "/ro") == "1";

	const QString canon = QFileInfo(sys).canonicalFilePath();
	d.isUsb = canon.contains("/usb");
	d.isCard = name.startsWith("mmcblk");
	// "SD" is a card, "MMC" is nearly always the eMMC soldered in the computer, which can hold
	// another system: hidden by default, like a hard drive
	if (d.isCard && readTextFile(sys + "/device/type") == "MMC")
		d.isHdd = true;

	const auto props = udevProperties(sys);
	d.vendor = udevString(props, "ID_VENDOR_ENC", "ID_VENDOR");
	d.model = udevString(props, "ID_MODEL_ENC", "ID_MODEL");
	if (d.vendor.isEmpty())
		d.vendor = readTextFile(sys + "/device/vendor");
	if (d.model.isEmpty())
		d.model = readTextFile(sys + "/device/model");
	if (d.model.isEmpty() && d.isCard)
		d.model = readTextFile(sys + "/device/name");
	d.serial = props.value("ID_SERIAL_SHORT");
	d.bus = props.value("ID_BUS");
	if (d.bus.isEmpty())
		d.bus = d.isUsb ? "usb" : (d.isCard ? "mmc" : (name.startsWith("nvme") ? "nvme" : "scsi"));
	d.ptType = props.value("ID_PART_TABLE_TYPE");

	QString usbDriver;
	if (d.isUsb) {
		QString usbDev = findUp(canon, "idVendor");
		if (!usbDev.isEmpty()) {
			d.vid = (uint16_t)readTextFile(usbDev + "/idVendor").toUInt(nullptr, 16);
			d.pid = (uint16_t)readTextFile(usbDev + "/idProduct").toUInt(nullptr, 16);
		}
		QString iface = findUp(canon, "bInterfaceClass");
		if (!iface.isEmpty())
			usbDriver = QFileInfo(QFileInfo(iface + "/driver").symLinkTarget()).fileName();
		// USB card readers report as removable USB mass storage
		if (d.model.contains("Card", Qt::CaseInsensitive) || d.model.contains("Reader", Qt::CaseInsensitive) ||
		    d.model.contains("SD/MMC", Qt::CaseInsensitive))
			d.isCard = true;
		d.isHdd = !d.isCard && hddScore(d, usbDriver) > 0;
	}

	// Partitions
	const QStringList entries = QDir(sys).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
	const QList<MountEntry> mounts = readMounts();
	for (const QString& e : entries) {
		if (!e.startsWith(name) || !QFileInfo::exists(sys + "/" + e + "/partition"))
			continue;
		PartitionInfo p;
		p.name = e;
		p.devPath = "/dev/" + e;
		p.size = readTextFile(sys + "/" + e + "/size").toULongLong() * 512ULL;
		const auto pp = udevProperties(sys + "/" + e);
		p.fsType = pp.value("ID_FS_TYPE");
		p.label = udevString(pp, "ID_FS_LABEL_ENC", "ID_FS_LABEL");
		const QString majmin = readTextFile(sys + "/" + e + "/dev");
		for (const MountEntry& m : mounts) {
			if (m.majmin == majmin || m.source == p.devPath) {
				p.mountPoint = m.mountPoint;
				break;
			}
		}
		if (d.label.isEmpty() && !p.label.isEmpty())
			d.label = p.label;
		d.partitions.append(p);
	}
	// Super floppy (file system on the whole disk)
	if (d.label.isEmpty())
		d.label = udevString(props, "ID_FS_LABEL_ENC", "ID_FS_LABEL");

	*out = d;
	return true;
}

QList<DeviceInfo> enumerateDevices(const EnumerateOptions& opts, int* hidden)
{
	static const char* const skip[] = { "loop", "ram", "zram", "dm-", "md", "sr", "fd", "nbd", "mtdblock", "drbd" };
	QList<DeviceInfo> list;
	if (hidden)
		*hidden = 0;
	const QSet<QString> sysDisks = systemDisks();
	const QStringList names = QDir("/sys/block").entryList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::System, QDir::Name);
	for (const QString& n : names) {
		bool skipped = isMmcHardwareArea(n);
		for (const char* s : skip)
			if (n.startsWith(QLatin1String(s)))
				skipped = true;
		if (skipped)
			continue;
		DeviceInfo d;
		if (!queryDevice(n, &d) || d.size == 0)
			continue;
		d.isSystem = sysDisks.contains(n);
		if (d.isSystem) {
			logDebug(QStringLiteral("Ignoring system disk %1").arg(d.devPath));
			continue;
		}
		bool show = false;
		if (d.isCard || d.isUsb)
			show = !d.isHdd || opts.listUsbHdd;
		if (opts.listFixed)
			show = true;
		if (!show) {
			if (hidden && d.isHdd)
				(*hidden)++;
			logDebug(QStringLiteral("Ignoring %1 (%2%3)").arg(d.devPath,
				d.isUsb ? "USB HDD" : (d.isCard ? "eMMC" : "fixed disk"),
				d.isHdd ? ", enable 'List USB Hard Drives'" : ""));
			continue;
		}
		list.append(d);
	}
	return list;
}

QString DeviceInfo::displayName() const
{
	QString l = label;
	if (l.isEmpty()) {
		l = (vendor + " " + model).simplified();
		if (l.isEmpty())
			l = STR_NO_LABEL;
	}
	return QStringLiteral("%1 (%2) [%3]").arg(l, devPath, formatSize(size, true));
}

QString DeviceInfo::description() const
{
	QString s = (vendor + " " + model).simplified();
	if (isUsb && vid)
		s += QStringLiteral(" (USB %1:%2)").arg(vid, 4, 16, QChar('0')).arg(pid, 4, 16, QChar('0'));
	return s;
}

bool DeviceInfo::isMounted() const
{
	for (const auto& p : partitions)
		if (!p.mountPoint.isEmpty())
			return true;
	return false;
}

// ---------------------------------------------------------------------------
// DeviceMonitor
// ---------------------------------------------------------------------------

DeviceMonitor::DeviceMonitor(QObject* parent) : QObject(parent)
{
	m_debounce.setSingleShot(true);
	// Leave udev time to update its database before we read it
	m_debounce.setInterval(1000);
	connect(&m_debounce, &QTimer::timeout, this, &DeviceMonitor::devicesChanged);

	m_fd = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT);
	if (m_fd < 0) {
		logInfo(QStringLiteral("Could not open uevent socket: hotplug disabled"));
		return;
	}
	sockaddr_nl addr = {};
	addr.nl_family = AF_NETLINK;
	addr.nl_pid = 0;
	addr.nl_groups = 1;  // kernel uevents
	if (bind(m_fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
		logInfo(QStringLiteral("Could not bind uevent socket: hotplug disabled"));
		close(m_fd);
		m_fd = -1;
		return;
	}
	m_notifier = new QSocketNotifier(m_fd, QSocketNotifier::Read, this);
	connect(m_notifier, &QSocketNotifier::activated, this, &DeviceMonitor::onReadable);
}

DeviceMonitor::~DeviceMonitor()
{
	if (m_fd >= 0)
		close(m_fd);
}

void DeviceMonitor::onReadable()
{
	char buf[8192];
	ssize_t n;
	bool relevant = false;
	while ((n = recv(m_fd, buf, sizeof(buf) - 1, 0)) > 0) {
		buf[n] = 0;
		// The message is a list of NUL separated "KEY=VALUE" strings
		for (ssize_t i = 0; i < n; i += (ssize_t)strlen(buf + i) + 1) {
			if (strcmp(buf + i, "SUBSYSTEM=block") == 0)
				relevant = true;
		}
	}
	// Events were dropped (the socket buffer was full): one of them may have been about a drive
	if (n < 0 && errno == ENOBUFS)
		relevant = true;
	if (relevant)
		m_debounce.start();
}

}  // namespace isolx
