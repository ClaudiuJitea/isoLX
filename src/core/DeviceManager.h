/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Device enumeration and hotplug. Replaces Rufus's dev.c (SetupAPI) and the
 * drive property queries of drive.c with sysfs, udev's database and a
 * NETLINK_KOBJECT_UEVENT socket. Works without root.
 */
#pragma once

#include <QList>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>

class QSocketNotifier;

namespace isolx {

struct PartitionInfo {
	QString name;        // sdb1
	QString devPath;     // /dev/sdb1
	QString fsType;      // vfat, ntfs, ...
	QString label;
	QString mountPoint;  // first mount point, if mounted
	uint64_t size = 0;
};

struct DeviceInfo {
	QString name;      // sdb
	QString devPath;   // /dev/sdb
	QString vendor;
	QString model;
	QString serial;
	QString bus;       // usb, mmc, ata, nvme, scsi, virtio
	QString label;     // label of the first partition that has one
	QString ptType;    // dos, gpt or empty
	uint16_t vid = 0, pid = 0;
	uint64_t size = 0;
	uint32_t sectorSize = 512;
	bool removable = false;
	bool readOnly = false;
	bool isUsb = false;
	bool isCard = false;
	bool isHdd = false;     // USB disk that looks like a hard drive, or eMMC (hidden unless "List USB Hard Drives")
	bool isSystem = false;  // holds /, /boot, /home, swap ... never offered
	QList<PartitionInfo> partitions;

	QString displayName() const;  // "LABEL (/dev/sdb) [32 GB]"
	QString description() const;  // "Kingston DataTraveler 3.0 (USB 0951:1666)"
	bool isMounted() const;
};

struct EnumerateOptions {
	bool listUsbHdd = false;  // Rufus: "List USB Hard Drives"
	bool listFixed = false;   // debug: list every non-system disk
};

// Enumerate block devices that are candidate targets. 'hidden' counts the ones that
// only opts.listUsbHdd would add.
QList<DeviceInfo> enumerateDevices(const EnumerateOptions& opts, int* hidden = nullptr);
// Read everything known about one disk (by kernel name, e.g. "sdb"). Valid=false if missing.
bool queryDevice(const QString& name, DeviceInfo* out);
// Names of the whole disks ("sda", "nvme0n1") that back mounted system paths or swap.
QSet<QString> systemDisks();
// Names of the whole disks that hold a file, through partitions, LUKS, LVM, btrfs...
QSet<QString> disksOfFile(const QString& path);
// The boot, RPMB and general purpose areas of an eMMC (mmcblk0boot0...): firmware, not disks
bool isMmcHardwareArea(const QString& name);
// Partition device path: sdb + 1 -> /dev/sdb1, nvme0n1 + 1 -> /dev/nvme0n1p1
QString partitionPath(const QString& diskName, int number);

// Hotplug notifications for block devices, debounced.
class DeviceMonitor : public QObject {
	Q_OBJECT
public:
	explicit DeviceMonitor(QObject* parent = nullptr);
	~DeviceMonitor() override;
	bool isActive() const { return m_fd >= 0; }

signals:
	void devicesChanged();

private:
	void onReadable();
	int m_fd = -1;
	QSocketNotifier* m_notifier = nullptr;
	QTimer m_debounce;
};

}  // namespace isolx
