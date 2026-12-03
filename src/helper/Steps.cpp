/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2025 Pete Batard (Rufus format.c: FormatThread)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The sequence follows Rufus's FormatThread: open and lock, clear MBR/GPT,
 * (DD write), partition, format, MBR/SBR, PBR, file copy (+ Syslinux), finalize.
 * Unlike Rufus, ldlinux.sys is installed after the file copy, then mapped and
 * patched with the file system unmounted.
 */
#include "Steps.h"
#include "WinCustomize.h"
#include <QTemporaryDir>
#include "DriveTools.h"
#include "BlockDevice.h"
#include "BootRecords.h"
#include "Formatter.h"
#include "ImageWriter.h"
#include "IsoExtractor.h"
#include "PartitionTable.h"
#include "Protocol.h"

#include "core/DeviceManager.h"
#include "core/ImageScanner.h"
#include "core/Util.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <sys/mount.h>
#include <unistd.h>

namespace isolx {

namespace {

constexpr uint64_t kClearTop = 8 * MB;     // MAX_SECTORS_TO_CLEAR * 512 in Rufus
constexpr uint64_t kClearBottom = 1 * MB;  // MAX_SECTORS_TO_CLEAR / 8

// A temporary mount that is always undone
class TempMount {
public:
	~TempMount() { unmount(); }
	bool mount(const QString& device, int fs, QString* error)
	{
		char tmpl[] = "/run/isolx-XXXXXX";
		if (!mkdtemp(tmpl)) {
			char tmpl2[] = "/tmp/isolx-XXXXXX";
			if (!mkdtemp(tmpl2)) {
				*error = QStringLiteral("Could not create a mount point: %1").arg(strerror(errno));
				return false;
			}
			m_dir = QString::fromUtf8(tmpl2);
		} else {
			m_dir = QString::fromUtf8(tmpl);
		}
		const QByteArray dev = device.toUtf8(), dir = m_dir.toUtf8();
		const QByteArray type = mountType(fs).toUtf8(), opts = mountOptions(fs).toUtf8();
		const unsigned long flags = MS_NOSUID | MS_NODEV | MS_NOEXEC;
		if (::mount(dev.constData(), dir.constData(), type.constData(), flags, opts.isEmpty() ? nullptr : opts.constData()) == 0) {
			m_mounted = true;
			proto::log(QStringLiteral("Mounted %1 (%2) on %3").arg(device, QString::fromUtf8(type), m_dir));
			return true;
		}
		const int e = errno;
		// NTFS: the kernel's ntfs3 driver may be missing, use ntfs-3g
		if (fs == FS_NTFS) {
			QString tool = findTool("ntfs-3g");
			if (!tool.isEmpty() && runTool({ tool, "-o", "nosuid,nodev,noexec,big_writes", device, m_dir }, error)) {
				m_mounted = true;
				return true;
			}
		}
		*error = QStringLiteral("Could not mount %1 as %2: %3").arg(device, QString::fromUtf8(type), strerror(e));
		rmdir(dir.constData());
		m_dir.clear();
		return false;
	}
	bool unmount(QString* error = nullptr)
	{
		if (m_mounted) {
			const QByteArray dir = m_dir.toUtf8();
			::sync();
			bool ok = false;
			for (int i = 0; i < 10 && !ok; i++) {
				ok = umount2(dir.constData(), 0) == 0;
				if (!ok && errno == EBUSY)
					usleep(500 * 1000);
				else if (!ok)
					break;
			}
			if (!ok) {
				if (error)
					*error = QStringLiteral("Could not unmount %1: %2").arg(m_dir, strerror(errno));
				umount2(dir.constData(), MNT_DETACH);
			}
			m_mounted = false;
			if (!ok)
				return false;
		}
		if (!m_dir.isEmpty()) {
			rmdir(m_dir.toUtf8().constData());
			m_dir.clear();
		}
		return true;
	}
	QString dir() const { return m_dir; }

private:
	QString m_dir;
	bool m_mounted = false;
};

bool checkCancel(QString* error)
{
	if (proto::cancelled()) {
		*error = "Cancelled";
		return true;
	}
	return false;
}

bool clearMbrGpt(BlockDevice& dev, QString* error)
{
	proto::progress(proto::OP_ZERO_MBR, 0, "Clearing MBR/GPT structures");
	proto::status("Clearing MBR/GPT structures...");
	const uint64_t top = std::min<uint64_t>(kClearTop, dev.size());
	if (!dev.zero(0, top, error))
		return false;
	proto::log(QStringLiteral("Zeroed %1 at the top of the drive").arg(formatSize(top)));
	if (dev.size() > kClearTop + kClearBottom) {
		if (!dev.zero(dev.size() - kClearBottom, kClearBottom, error))
			return false;
		proto::log(QStringLiteral("Zeroed %1 at the end of the drive").arg(formatSize(kClearBottom)));
	}
	return dev.sync(error);
}

bool zeroDrive(BlockDevice& dev, QString* error)
{
	proto::status("Zeroing drive...");
	const uint64_t chunk = 4 * MB;
	QElapsedTimer t;
	t.start();
	for (uint64_t off = 0; off < dev.size(); off += chunk) {
		if (checkCancel(error))
			return false;
		if (!dev.zero(off, std::min(chunk, dev.size() - off), error))
			return false;
		if (t.elapsed() > 250) {
			proto::progressBytes(proto::OP_ZERO_MBR, off, dev.size(), "Zeroing drive");
			t.restart();
		}
	}
	return dev.sync(error);
}

}  // namespace

bool runSave(const Job& job, int outFd, QString* error)
{
	proto::log("Job options:\n" + job.describe());
	QString name;
	if (!validateTargetDevice(job.device, job.expectedSize, &name, error))
		return false;
	if (fileIsOnDisk(outFd, name)) {
		*error = "The image can't be saved on the drive that is being saved";
		return false;
	}
	// Mounted partitions stay mounted (Rufus does the same): flush what they hold first
	sync();
	BlockDevice dev;
	if (!dev.openReadOnly(job.device, error))
		return false;
	proto::log(QStringLiteral("Saving %1 (%2)").arg(job.device, formatSize(dev.size())));
	if (!saveDrive(dev, outFd, job.saveFormat, error))
		return false;
	proto::progress(proto::OP_FINALIZE, 100, "Done");
	return true;
}

bool runJob(const Job& job, const BootFilesData& files, QString* error)
{
	proto::log("Job options:\n" + job.describe());
	QString name;
	if (!validateTargetDevice(job.device, job.expectedSize, &name, error))
		return false;

	ImageReport img;
	if (job.mode == Job::Mode::IsoExtract) {
		QString scanErr;
		if (!scanImage(job.imagePath, &img, &scanErr)) {
			*error = scanErr;
			return false;
		}
		if (!img.isIso) {
			*error = "The image is not an ISO image: use DD mode";
			return false;
		}
		if (isFat(job.fs) && img.has4GBFile) {
			// Only a >4GB install.wim/esd can be split for FAT32 (has4GBFile == 0x11)
			if (img.has4GBFile != 0x11) {
				*error = "This ISO contains a file larger than 4 GB, which FAT32 can't store. Select NTFS.";
				return false;
			}
			if (wimlibImagex().isEmpty()) {
				*error = "This ISO has an install.wim larger than 4 GB: wimlib-imagex (package 'wimtools' or "
				         "'wimlib') is needed to split it for FAT32. Install it, or select NTFS.";
				return false;
			}
		}
		if (job.persistenceSize != 0 && !img.hasPersistence()) {
			*error = "This image does not support persistence";
			return false;
		}
		if (job.unattendFlags != 0 && !img.hasWininst()) {
			*error = "Windows User Experience options need a Windows installation image";
			return false;
		}
	}

	// Unmount everything on the drive (Rufus: unassign drive letters + lock)
	proto::progress(proto::OP_ANALYZE, 0, "Unmounting");
	QStringList unmounted;
	if (!unmountAll(name, &unmounted, error))
		return false;
	for (const QString& m : unmounted)
		proto::log(QStringLiteral("Unmounted %1").arg(m));

	BlockDevice dev;
	if (!dev.open(job.device, error)) {
		const QStringList users = processesUsing(name);
		if (!users.isEmpty())
			*error += QStringLiteral("\nProcesses using the device: %1").arg(users.join(", "));
		return false;
	}
	proto::log(QStringLiteral("Opened %1: %2, %3 bytes per sector").arg(job.device, formatSize(dev.size())).arg(dev.sectorSize()));

	// Rufus: the bad blocks check comes first, then the MBR/GPT is cleared
	if (job.checkBadBlocks) {
		if (!checkBadBlocks(job.device, dev.size(), job.badBlocksType, job.detectFakes, error)) {
			QString ignored;
			clearMbrGpt(dev, &ignored);
			return false;
		}
	}

	if (job.zeroDrive) {
		if (!zeroDrive(dev, error))
			return false;
	}

	if (!clearMbrGpt(dev, error) || checkCancel(error))
		return false;

	// ---------------------------------------------------------------- DD mode
	if (job.mode == Job::Mode::DDImage) {
		if (!writeImage(dev, job.imagePath, job.compression, error))
			return false;
		QString rrErr;
		if (!dev.rereadPartitions(&rrErr))
			proto::log("Warning: " + rrErr);
		dev.close();
		proto::progress(proto::OP_FINALIZE, 100, "Done");
		return true;
	}

	// ---------------------------------------------------------- Partitioning
	proto::progress(proto::OP_PARTITION, 0, "Partitioning");
	proto::status("Partitioning...");
	LayoutRequest lr;
	lr.scheme = job.partitionScheme;
	lr.sectorSize = dev.sectorSize();
	lr.diskSize = dev.size();
	lr.fs = job.fs;
	lr.bootable = job.bootType != BT_NON_BOOTABLE;
	lr.oldBiosFixes = job.oldBiosFixes;
	if (job.extraPartitions & XP_PERSISTENCE)
		lr.persistenceSize = job.persistenceSize;
	QByteArray uefiNtfsImage;
	if (job.extraPartitions & XP_UEFI_NTFS) {
		const QString p = findDataFile("uefi-ntfs.img");
		QFile f(p);
		if (p.isEmpty() || !f.open(QIODevice::ReadOnly)) {
			*error = "Could not find uefi-ntfs.img (the UEFI:NTFS boot partition image)";
			return false;
		}
		uefiNtfsImage = f.readAll();
		lr.uefiNtfsSize = (uint64_t)uefiNtfsImage.size();
		if (job.partitionScheme == PS_SFD) {
			*error = "UEFI:NTFS requires a partition table";
			return false;
		}
	}
	PartitionLayout layout;
	if (!computeLayout(lr, &layout, error))
		return false;
	proto::log(layout.describe());
	for (const DiskWrite& w : buildPartitionTable(layout))
		if (!dev.writeAt(w.first, w.second.constData(), (size_t)w.second.size(), error))
			return false;
	const int uefiIdx = layout.indexOf("uefi-ntfs");
	if (uefiIdx >= 0) {
		const auto& p = layout.parts[(size_t)uefiIdx];
		proto::log(QStringLiteral("Writing UEFI:NTFS partition (%1)").arg(formatSize((uint64_t)uefiNtfsImage.size())));
		if (!dev.writeAt(p.startLba * layout.sectorSize, uefiNtfsImage.constData(), (size_t)uefiNtfsImage.size(), error))
			return false;
	}
	// Clear the start of each partition so no stale file system signature survives
	for (size_t i = 0; i < layout.parts.size(); i++) {
		if ((int)i == uefiIdx)
			continue;
		const auto& p = layout.parts[i];
		if (!dev.zero(p.startLba * layout.sectorSize, std::min<uint64_t>(MB, p.sizeLba * layout.sectorSize), error))
			return false;
	}
	if (!dev.sync(error))
		return false;
	if (!dev.rereadPartitions(error))
		return false;
	// mkfs and mount need the device: release our exclusive claim
	dev.close();

	const int nparts = (int)layout.parts.size();
	QString target = job.device;
	if (job.partitionScheme != PS_SFD) {
		if (!waitForPartitions(name, nparts, 15000)) {
			*error = "The new partitions did not appear in /dev";
			return false;
		}
		target = partitionPath(name, layout.indexOf("main") + 1);
	}
	if (checkCancel(error))
		return false;
	// The desktop may automount the UEFI:NTFS partition as soon as it appears
	unmounted.clear();
	unmountAll(name, &unmounted, error);

	// -------------------------------------------------------------- Format
	// The persistence partition first (Rufus: before any file system Windows would recognize)
	const int persistIdx = layout.indexOf("persistence");
	if (persistIdx >= 0) {
		proto::progress(proto::OP_FORMAT, 0, "Formatting (persistence)");
		if (!formatPersistence(partitionPath(name, persistIdx + 1), img.usesCasper, layout.sectorSize, job.quickFormat, error))
			return false;
		if (checkCancel(error))
			return false;
	}
	proto::progress(proto::OP_FORMAT, 0, QStringLiteral("Formatting (%1)").arg(fsName(job.fs)));
	FormatRequest fr;
	fr.target = target;
	fr.fs = job.fs;
	fr.clusterSize = job.clusterSize;
	fr.sectorSize = layout.sectorSize;
	fr.label = job.label;
	fr.quick = job.quickFormat;
	if (job.partitionScheme == PS_SFD)
		fr.startSector = 0;
	else
		fr.startSector = (int64_t)layout.parts[(size_t)layout.indexOf("main")].startLba;
	if (!formatPartition(fr, error))
		return false;
	proto::progress(proto::OP_FORMAT, 100, "Formatted");
	if (checkCancel(error))
		return false;

	// ---------------------------------------------------------- Boot records
	BootSetup bs;
	bs.bootType = job.bootType;
	bs.partitionScheme = job.partitionScheme;
	bs.targetSystem = job.targetSystem;
	bs.fs = job.fs;
	bs.allowDualUefiBios = job.allowDualUefiBios;
	bs.useCustomMbr = job.useCustomMbr;
	bs.img = job.mode == Job::Mode::IsoExtract ? &img : nullptr;
	bs.sectorSize = layout.sectorSize;
	bs.firstPartOffset = layout.parts.empty() ? 0 : layout.parts.front().startLba * layout.sectorSize;
	bs.dosKeyboard = job.dosKeyboard;
	bs.dosCodepage = job.dosCodepage;
	bs.files = files;
	const VolumeBoot vb = volumeBootKind(bs);
	if (job.partitionScheme != PS_SFD && needsMbrWrite(bs)) {
		// Rufus writes the MBR after formatting, so that nothing overwrites it
		proto::progress(proto::OP_FIX_MBR, 0, "Writing master boot record");
		proto::status("Writing master boot record...");
		BlockDevice disk;
		if (!disk.open(job.device, error) || !writeMbr(disk.fd(), bs, error) || !writeSbr(disk.fd(), bs, error) ||
		    !disk.sync(error))
			return false;
		disk.close();
	}
	if (vb == VolumeBoot::Pbr) {
		proto::status("Writing partition boot record...");
		BlockDevice vol;
		if (!vol.open(target, error) || !writePbr(vol.fd(), 0, bs, error) || !vol.sync(error))
			return false;
		vol.close();
	}
	if (checkCancel(error))
		return false;

	// ------------------------------------------------- Copy files (ISO, DOS...)
	const bool needsMount = job.mode == Job::Mode::IsoExtract || vb == VolumeBoot::Syslinux ||
	                        job.bootType == BT_FREEDOS || job.bootType == BT_GRUB4DOS;
	QByteArray ntfsBss;
	if (needsMount) {
		proto::progress(proto::OP_FILE_COPY, 0, job.mode == Job::Mode::IsoExtract ? "Copying ISO files" : "Copying files");
		// udev may have reacted to the new file system: wait, then make sure nothing has it mounted
		if (job.partitionScheme != PS_SFD)
			waitForPartitions(name, nparts, 5000);
		unmountAll(name, &unmounted, error);
		TempMount mnt;
		if (!mnt.mount(target, job.fs, error))
			return false;
		if (job.mode == Job::Mode::IsoExtract) {
			ExtractStats stats;
			ExtractOptions eo;
			eo.fs = job.fs;
			eo.totalBytes = img.projectedSize;
			// Without an md5sum.txt on the image, validation needs one: hash while copying
			eo.computeMd5 = job.validateMd5 && img.hasMd5sum != 1;
			eo.splitInstallWim = img.has4GBFile == 0x11;
			eo.patchConfigs = true;
			eo.fix.persistence = persistIdx >= 0;
			eo.fix.isoLabel = img.label;
			eo.fix.usbLabel = toValidLabel(job.label, job.fs);
			// Red Hat netinst media must keep inst.stage2: Rufus goes by the image file name
			eo.fix.rh8Derivative = img.rh8Derivative && !job.originalImagePath.contains("netinst");
			eo.hasEfiSyslinux = img.hasEfiSyslinux;
			const QString image = job.imagePath;
			eo.splitWim = [&image](const QString& path, const QString& swm, uint64_t size,
			                       const std::function<void(int)>& onPct, QString* err) {
				return splitWimFromIso(image, path, swm, size, onPct, err);
			};
			if (!extractIso(job.imagePath, mnt.dir(), eo, &stats, error))
				return false;
			if (img.hasSyslinux() && !writeSyslinuxCfg(mnt.dir(), img, error))
				return false;
			ModifiedFiles modified;
			for (const QString& p : stats.patched)
				modified.add(p);
			if (job.unattendFlags != 0 &&
			    !applyWindowsCustomization(mnt.dir(), img, job.unattendFlags, job.unattendXml.toUtf8(),
			                               job.validateMd5, &modified, error))
				return false;
			if (!updateMd5Sum(mnt.dir(), img, job.validateMd5, stats.md5, modified, error))
				return false;
		}
		if (job.bootType == BT_FREEDOS && !installFreeDos(mnt.dir(), bs, error))
			return false;
		if (job.bootType == BT_GRUB4DOS && !installGrub4dos(mnt.dir(), bs, error))
			return false;
		if (vb == VolumeBoot::Syslinux) {
			proto::progress(proto::OP_FIX_MBR, 50, "Installing Syslinux");
			if (!syslinuxInstallFiles(mnt.dir(), bs, error))
				return false;
			if (job.fs == FS_NTFS && !syslinuxPatchMounted(mnt.dir(), bs, &ntfsBss, error))
				return false;
		}
		proto::progress(proto::OP_FINALIZE, 0, "Finalizing");
		proto::status("Finalizing, please wait...");
		if (!mnt.unmount(error))
			return false;
	}
	if (vb == VolumeBoot::Syslinux) {
		// ldlinux.sys must not move from here on: patch it in place, then write the boot sector
		BlockDevice vol;
		if (!vol.open(target, error))
			return false;
		const bool ok = job.fs == FS_NTFS ? syslinuxWriteBootSector(vol.fd(), 0, ntfsBss, job.fs, error)
		                                  : syslinuxPatchVolume(vol.fd(), 0, bs, error);
		if (!ok || !vol.sync(error))
			return false;
		vol.close();
	}

	// ------------------------------------------------------------ Finalize
	proto::progress(proto::OP_FINALIZE, 50, "Finalizing");
	::sync();
	unmounted.clear();
	unmountAll(name, &unmounted, error);
	BlockDevice fin;
	QString finErr;
	if (fin.open(job.device, &finErr)) {
		fin.sync(&finErr);
		fin.close();
	}
	proto::progress(proto::OP_FINALIZE, 100, "Done");
	return true;
}

}  // namespace isolx
