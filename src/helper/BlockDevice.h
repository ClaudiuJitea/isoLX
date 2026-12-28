/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Raw access to a whole-disk block device (replaces GetPhysicalHandle(),
 * IOCTL_DISK_* and the locking code of Rufus's drive.c).
 */
#pragma once

#include <QString>
#include <QStringList>
#include <cstdint>

namespace isolx {

class BlockDevice {
public:
	~BlockDevice();
	// Opens O_RDWR|O_EXCL. Works on regular files too (used by tests).
	bool open(const QString& path, QString* error);
	// Read only and shared: for saving a drive that may have mounted partitions
	bool openReadOnly(const QString& path, QString* error);
	void close();
	bool isOpen() const { return m_fd >= 0; }
	int fd() const { return m_fd; }
	uint64_t size() const { return m_size; }
	uint32_t sectorSize() const { return m_sectorSize; }
	bool isBlockDevice() const { return m_isBlock; }

	bool writeAt(uint64_t offset, const void* data, size_t len, QString* error);
	bool readAt(uint64_t offset, void* data, size_t len, QString* error);
	bool zero(uint64_t offset, uint64_t len, QString* error);
	bool sync(QString* error);
	// Ask the kernel to re-read the partition table (BLKRRPART), retrying while busy
	bool rereadPartitions(QString* error);

private:
	bool openWith(const QString& path, int flags, QString* error);
	int m_fd = -1;
	uint64_t m_size = 0;
	uint32_t m_sectorSize = 512;
	bool m_isBlock = false;
};

// Validate that 'path' is a whole disk we may write to. Fills the kernel name.
bool validateTargetDevice(const QString& path, uint64_t expectedSize, QString* kernelName, QString* error);
// Unmount every partition of the disk (and the disk itself). Lists mount points unmounted.
bool unmountAll(const QString& kernelName, QStringList* unmounted, QString* error);
// Processes that hold the disk or one of its partitions open (port of process.c)
QStringList processesUsing(const QString& kernelName);
// Ask the drive to eject its medium (SCSI START STOP UNIT), once nothing is mounted. A USB stick
// then reports no medium until it is plugged in again: it can be removed.
bool ejectDrive(const QString& kernelName, QString* error);
// Wait for /dev/<partition> nodes to appear (after BLKRRPART)
bool waitForPartitions(const QString& kernelName, int count, int timeoutMs);
// Run an external tool without a shell. Output goes to the log. timeoutMs 0: no limit.
bool runTool(const QStringList& argv, QString* error, int timeoutMs = 30 * 60 * 1000);

}  // namespace isolx
