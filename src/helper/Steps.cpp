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
#include "Verify.h"
#include "WinToGo.h"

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
constexpr uint64_t kEspSize = 260 * MB;    // Windows To Go, as Rufus: also right for 4K sectors
constexpr uint64_t kMsrSize = 128 * MB;

// A temporary mount that is always undone
class TempMount {
public:
	~TempMount() { unmount(); }
	bool mount(const QString& device, int fs, QString* error, bool readOnly = false)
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
		const unsigned long flags = MS_NOSUID | MS_NODEV | MS_NOEXEC | (readOnly ? (unsigned long)MS_RDONLY : 0UL);
		if (::mount(dev.constData(), dir.constData(), type.constData(), flags, opts.isEmpty() ? nullptr : opts.constData()) == 0) {
			m_mounted = true;
			proto::log(QStringLiteral("Mounted %1 (%2) on %3").arg(device, QString::fromUtf8(type), m_dir));
			return true;
		}
		const int e = errno;
		// NTFS: the kernel's ntfs3 driver may be missing, use ntfs-3g
		if (fs == FS_NTFS) {
			QString tool = findTool("ntfs-3g");
			if (!tool.isEmpty() && runTool({ tool, "-o", QStringLiteral("nosuid,nodev,noexec,big_writes") +
			                                        (readOnly ? ",ro" : ""), device, m_dir }, error)) {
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

// Rufus's SetAutorun(): the name and the icon that Windows shows for the drive. The label in
// autorun.inf can be longer than the volume label, and use any character.
void createAutorun(const QString& root, const QString& label)
{
	const QString inf = root + "/autorun.inf", ico = root + "/autorun.ico";
	if (QFileInfo::exists(inf)) {
		proto::log("An autorun.inf already exists - keeping it");
		return;
	}
	const QString src = findDataFile("autorun.ico");
	QString text = QStringLiteral("; Created by isoLX\r\n[autorun]\r\n");
	const bool hasIcon = QFileInfo::exists(ico) || (!src.isEmpty() && QFile::copy(src, ico));
	if (hasIcon)
		text += "icon  = autorun.ico\r\n";
	QString l = label.simplified();
	if (!l.isEmpty())
		text += "label = " + l + "\r\n";
	// Windows expects UTF-16 with a byte order mark
	QByteArray data("\xFF\xFE", 2);
	for (const QChar c : text) {
		data.append((char)(c.unicode() & 0xFF));
		data.append((char)(c.unicode() >> 8));
	}
	QFile f(inf);
	if (f.open(QIODevice::WriteOnly) && f.write(data) == data.size())
		proto::log(QStringLiteral("Created 'autorun.inf'%1").arg(hasIcon ? " with an icon" : ""));
	else
		proto::log(QStringLiteral("Warning: could not create 'autorun.inf': %1").arg(f.errorString()));
}

// What verifyFiles() must find: the digests taken while copying, except for the files that
// were changed afterwards ('changed'), which are hashed again now.
QHash<QString, QByteArray> expectedFiles(const QString& root, int fs, const ExtractStats& stats, const QStringList& changed)
{
	// Names that only differ by their case are one file on FAT, exFAT and NTFS: the last one wins
	auto key = [fs](const QString& p) { return isExt(fs) ? p : p.toLower(); };
	QHash<QString, QPair<QString, QByteArray>> byKey;
	for (const auto& m : stats.md5)
		byKey.insert(key(m.first), m);
	for (const QString& p : changed) {
		if (QFileInfo(root + p).isFile())
			byKey.insert(key(p), { p, md5File(root + p) });
		else
			byKey.remove(key(p));
	}
	QHash<QString, QByteArray> out;
	for (const auto& m : std::as_const(byKey))
		out.insert(m.first, m.second);
	return out;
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

static bool runWriteJob(const Job& job, const BootFilesData& files, QString* name, QString* error);

bool runJob(const Job& job, const BootFilesData& files, QString* error)
{
	QString name;
	if (!runWriteJob(job, files, &name, error))
		return false;
	if (job.ejectWhenDone) {
		// The drive is good: a drive that can't be ejected is not a failure
		QString e;
		if (ejectDrive(name, &e))
			proto::log(QStringLiteral("Ejected %1: it can be unplugged").arg(job.device));
		else
			proto::log(QStringLiteral("Warning: could not eject %1: %2").arg(job.device, e));
	}
	proto::progress(proto::OP_FINALIZE, 100, "Done");
	return true;
}

static bool runWriteJob(const Job& job, const BootFilesData& files, QString* kernelName, QString* error)
{
	proto::log("Job options:\n" + job.describe());
	QString& name = *kernelName;
	if (!validateTargetDevice(job.device, job.expectedSize, &name, error))
		return false;

	// Before anything is unmounted: the image would be erased with the drive
	if (!job.imagePath.isEmpty() && disksOfFile(job.imagePath).contains(name)) {
		*error = QStringLiteral("The image is stored on %1, the drive that is going to be erased. Move it to another "
			"location and try again.").arg(job.device);
		return false;
	}

	ImageReport img;
	WimImage windows;
	const bool winToGo = job.winToGoIndex != 0;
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
		if (!winToGo && isFat(job.fs) && img.has4GBFile) {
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
		if (winToGo) {
			for (const WimImage& w : std::as_const(img.wimImages))
				if (w.index == job.winToGoIndex)
					windows = w;
			if (!img.hasWinToGo() || windows.index == 0) {
				*error = "This image does not hold a Windows that can be installed on the drive";
				return false;
			}
			if (wimlibImagex().isEmpty()) {
				*error = "Windows To Go needs wimlib-imagex (package 'wimtools' or 'wimlib')";
				return false;
			}
			if (windows.totalBytes + kEspSize + kMsrSize + 512 * MB > job.expectedSize) {
				*error = QStringLiteral("The drive is too small: this Windows needs at least %1")
					.arg(formatSize(windows.totalBytes + kEspSize + kMsrSize + 512 * MB));
				return false;
			}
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
		QList<BlockDigest> digests;
		if (!writeImage(dev, job.imagePath, job.compression, job.verifyWrite ? &digests : nullptr, error))
			return false;
		// Before the partitions are read again: the desktop could mount them, and change them
		if (job.verifyWrite && !verifyBlocks(job.device, digests, error))
			return false;
		QString rrErr;
		if (!dev.rereadPartitions(&rrErr))
			proto::log("Warning: " + rrErr);
		dev.close();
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
	if (job.extraPartitions & XP_PERSISTENCE)
		lr.persistenceSize = job.persistenceSize;
	lr.oldBiosFixes = job.oldBiosFixes;
	lr.clusterSize = job.clusterSize;
	if (winToGo && job.partitionScheme == PS_GPT) {
		lr.espSize = kEspSize;
		lr.msrSize = kMsrSize;
	}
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

	// ------------------------------------------------------- Windows To Go
	if (winToGo) {
		WinToGoRequest wr;
		wr.image = job.imagePath;
		wr.wimPath = img.wininstPaths.first();
		wr.imageIndex = job.winToGoIndex;
		wr.windowsPartition = target;
		wr.flags = job.unattendFlags;
		wr.unattendXml = job.unattendXml.toUtf8();
		const int espIdx = layout.indexOf("esp");
		if (espIdx >= 0) {
			wr.espPartition = partitionPath(name, espIdx + 1);
			FormatRequest er;
			er.target = wr.espPartition;
			er.fs = FS_FAT32;
			er.sectorSize = layout.sectorSize;
			er.clusterSize = std::max<uint32_t>(1024, layout.sectorSize);
			er.startSector = (int64_t)layout.parts[(size_t)espIdx].startLba;
			if (!formatPartition(er, error))
				return false;
		}
		// wimlib writes to the volume itself: nothing may have it mounted
		waitForPartitions(name, nparts, 5000);
		if (!unmountAll(name, &unmounted, error) || !applyWindowsImage(wr, error))
			return false;
		TempMount win, esp;
		if (!unmountAll(name, &unmounted, error) || !win.mount(target, FS_NTFS, error) ||
		    (espIdx >= 0 && !esp.mount(wr.espPartition, FS_FAT32, error)))
			return false;
		if (!installWindowsBoot(wr, layout, windows, win.dir(), espIdx >= 0 ? esp.dir() : QString(), error))
			return false;
		if (job.extendedLabel)
			createAutorun(win.dir(), job.label);
		if (job.verifyWrite)
			proto::log("Note: a Windows To Go drive is not verified");
		proto::progress(proto::OP_FINALIZE, 0, "Finalizing");
		proto::status("Finalizing, please wait...");
		if (!esp.unmount(error) || !win.unmount(error))
			return false;
	}

	// ------------------------------------------------- Copy files (ISO, DOS...)
	const bool needsMount = !winToGo && (job.mode == Job::Mode::IsoExtract || vb == VolumeBoot::Syslinux ||
	                        job.bootType == BT_FREEDOS || job.bootType == BT_GRUB4DOS || job.extendedLabel);
	QByteArray ntfsBss;
	QHash<QString, QByteArray> toVerify;
	QStringList splitWims;
	if (needsMount) {
		proto::progress(proto::OP_FILE_COPY, 0, job.mode == Job::Mode::IsoExtract ? "Copying ISO files" : "Copying files");
		// udev may have reacted to the new file system: wait, then make sure nothing has it mounted
		if (job.partitionScheme != PS_SFD)
			waitForPartitions(name, nparts, 5000);
		unmountAll(name, &unmounted, error);
		TempMount mnt;
		if (!mnt.mount(target, job.fs, error))
			return false;
		ExtractStats stats;
		QStringList changed;  // files written again after they were copied from the image
		if (job.mode == Job::Mode::IsoExtract) {
			ExtractOptions eo;
			eo.fs = job.fs;
			eo.totalBytes = img.projectedSize;
			// Without an md5sum.txt on the image, validation needs one: hash while copying
			const bool createMd5sum = job.validateMd5 && img.hasMd5sum != 1;
			eo.computeMd5 = createMd5sum || job.verifyWrite;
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
			if (!updateMd5Sum(mnt.dir(), img, job.validateMd5, createMd5sum ? stats.md5 : QList<QPair<QString, QByteArray>>(),
			                  modified, error))
				return false;
			changed = modified.paths;
			splitWims = stats.splitWims;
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
		if (job.extendedLabel && !isExt(job.fs))
			createAutorun(mnt.dir(), job.label);
		if (job.verifyWrite && job.mode == Job::Mode::IsoExtract) {
			for (const auto& m : std::as_const(stats.md5)) {
				// writeSyslinuxCfg(), updateMd5Sum() and syslinuxInstallFiles() may have replaced these
				const QString l = m.first.toLower();
				if (l.endsWith(".cfg") || l.startsWith("/md5sum") || l.startsWith("/ldlinux.") || l.startsWith("/efi/boot/"))
					changed << m.first;
			}
			toVerify = expectedFiles(mnt.dir(), job.fs, stats, changed);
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
	if (job.verifyWrite && job.mode == Job::Mode::IsoExtract && !winToGo) {
		// Mounted again: nothing is left of it in the page cache, the files come from the drive
		// The desktop may mount the new file system first, read-write: ours is then refused (EBUSY)
		TempMount mnt;
		bool mounted = false;
		for (int i = 0; i < 6 && !mounted && !checkCancel(error); i++) {
			if (i > 0)
				usleep(500 * 1000);
			unmounted.clear();
			mounted = unmountAll(name, &unmounted, error) && mnt.mount(target, job.fs, error, true);
		}
		if (!mounted || !verifyFiles(mnt.dir(), toVerify, error))
			return false;
		for (const QString& swm : std::as_const(splitWims))
			if (!verifySplitWim(mnt.dir() + swm, error))
				return false;
		if (!mnt.unmount(error))
			return false;
	}
	return true;
}

}  // namespace isolx
