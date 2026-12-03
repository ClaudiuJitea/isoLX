/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2026 Pete Batard (Rufus format.c, syslinux.c, dos.c, iso.c)
 * Copyright © 2003 Lars Munch Christensen, 1998-2008 H. Peter Anvin (Syslinux installer)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "BootRecords.h"
#include "Protocol.h"

#include "core/BootFiles.h"
#include "core/DosLocale.h"
#include "core/Util.h"

extern "C" {
#include "file.h"
}
#include "isolx_bootrec.h"
#include "isolx_syslinux.h"
// ms-sys (C)
extern "C" {
#include "br.h"
#include "fat16.h"
#include "fat32.h"
#include "ntfs.h"
#include "partition_info.h"
}

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <linux/fiemap.h>
#include <linux/fs.h>
#include <linux/msdos_fs.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <vector>

namespace isolx {

namespace {

void bootrecLog(const char* msg)
{
	proto::log(QString::fromUtf8(msg));
}

struct LogInit {
	LogInit() { isolx_bootrec_set_log(bootrecLog); }
} s_logInit;

// A FILE* that ms-sys functions accept, for fd at offset
struct MsSysFile {
	FAKE_FD fake;
	MsSysFile(int fd, uint64_t offset, uint32_t sectorSize)
	{
		isolx_fake_fd_init(&fake, fd, offset);
		set_bytes_per_sector(sectorSize);
	}
	FILE* fp() { return reinterpret_cast<FILE*>(&fake); }
};

bool preadAll(int fd, void* buf, size_t len, uint64_t off)
{
	uint8_t* p = static_cast<uint8_t*>(buf);
	while (len > 0) {
		const ssize_t r = pread(fd, p, len, (off_t)off);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return false;
		p += r;
		len -= (size_t)r;
		off += (uint64_t)r;
	}
	return true;
}

bool pwriteAll(int fd, const void* buf, size_t len, uint64_t off)
{
	const uint8_t* p = static_cast<const uint8_t*>(buf);
	while (len > 0) {
		const ssize_t w = pwrite(fd, p, len, (off_t)off);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return false;
		p += w;
		len -= (size_t)w;
		off += (uint64_t)w;
	}
	return true;
}

bool writeFile(const QString& path, const QByteArray& data, QString* error)
{
	QFile f(path);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(data) != data.size() || !f.flush()) {
		*error = QStringLiteral("Could not write '%1': %2").arg(path, f.errorString());
		return false;
	}
	fsync(f.handle());
	return true;
}

// FAT attributes of a file on a mounted vfat file system (Rufus sets them with CreateFile)
void setFatAttributes(const QString& path, uint32_t attrs)
{
	const int fd = ::open(path.toUtf8().constData(), O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return;
	if (ioctl(fd, FAT_IOCTL_SET_ATTRIBUTES, &attrs) != 0)
		proto::log(QStringLiteral("Note: could not set the attributes of '%1': %2").arg(path, strerror(errno)));
	::close(fd);
}

bool useSyslinuxV5(const BootSetup& s)
{
	return s.bootType == BT_SYSLINUX_V6 || (s.isImage() && (s.img->slVersion >> 8) >= 5);
}

// The ldlinux.sys / ldlinux.bss pair to install: downloaded for the image, else embedded
bool syslinuxData(const BootSetup& s, QByteArray* sys, QByteArray* bss, QString* error)
{
	if (s.isImage() && !s.files.ldlinuxSys.isEmpty() && !s.files.ldlinuxBss.isEmpty()) {
		*sys = s.files.ldlinuxSys;
		*bss = s.files.ldlinuxBss;
		proto::log(QStringLiteral("Using downloaded Syslinux %1%2 files").arg(s.img->slVersionStr, s.img->slVersionExt));
		return true;
	}
	const QString v = useSyslinuxV5(s) ? "v6" : "v4";
	*sys = readBootResource(s, QStringLiteral("syslinux/ldlinux_%1.sys").arg(v), error);
	if (sys->isEmpty())
		return false;
	*bss = readBootResource(s, QStringLiteral("syslinux/ldlinux_%1.bss").arg(v), error);
	return !bss->isEmpty();
}

// Directory of the image's Syslinux config, as Rufus passes it to syslinux_patch()
QByteArray syslinuxSubdir(const BootSetup& s)
{
	if (!s.isImage())
		return QByteArray();
	QByteArray cfg = s.img->cfgPath.toUtf8();
	const int i = cfg.lastIndexOf('/');
	if (i > 0)
		cfg.truncate(i);
	return cfg;
}

// Runs syslinux_patch() on copies of sys/bss for the given sector map
bool patchSyslinux(QByteArray* sys, QByteArray* bss, const std::vector<sector_t>& sectors, const BootSetup& s, QString* error)
{
	isolx_syslinux_set_sector_size(s.sectorSize);
	syslinux_ldlinux_buf[0] = reinterpret_cast<uint8_t*>(sys->data());
	syslinux_ldlinux_len[0] = (uint32_t)sys->size();
	syslinux_ldlinux_buf[1] = reinterpret_cast<uint8_t*>(bss->data());
	syslinux_ldlinux_len[1] = (uint32_t)bss->size();
	const QByteArray subdir = syslinuxSubdir(s);
	const int w = syslinux_patch(sectors.data(), (int)sectors.size(), 0, 0,
		subdir.isEmpty() ? nullptr : subdir.constData(), nullptr);
	syslinux_ldlinux_buf[0] = syslinux_ldlinux_buf[1] = nullptr;
	syslinux_ldlinux_len[0] = syslinux_ldlinux_len[1] = 0;
	if (w < 0) {
		*error = "Could not patch Syslinux files (ldlinux.sys may be damaged or not match ldlinux.bss)";
		return false;
	}
	return true;
}

}  // namespace

QByteArray readBootResource(const BootSetup& s, const QString& rel, QString* error)
{
	const QString path = s.dataDir.isEmpty() ? findDataFile(rel) : s.dataDir + "/" + rel;
	QFile f(path);
	if (path.isEmpty() || !f.open(QIODevice::ReadOnly)) {
		*error = QStringLiteral("Could not find the isoLX data file '%1'").arg(rel);
		return QByteArray();
	}
	return f.readAll();
}

bool needsMbrWrite(const BootSetup& s)
{
	// Rufus: "Thanks to Microsoft, we must fix the MBR AFTER the drive has been formatted"
	return s.partitionScheme == PS_MBR || (s.bootType != BT_NON_BOOTABLE && s.partitionScheme == PS_GPT);
}

VolumeBoot volumeBootKind(const BootSetup& s)
{
	if (s.bootType == BT_NON_BOOTABLE || s.bootType == BT_UEFI_NTFS || s.targetSystem == TT_UEFI)
		return VolumeBoot::None;
	if (s.partitionScheme != PS_MBR && s.partitionScheme != PS_SFD)
		return VolumeBoot::None;
	if (s.bootType == BT_SYSLINUX_V4 || s.bootType == BT_SYSLINUX_V6 ||
	    (s.isImage() && (s.img->hasSyslinux() || s.img->hasReactOS()) && (!s.img->hasWindows() || !s.allowDualUefiBios)))
		return VolumeBoot::Syslinux;
	return VolumeBoot::Pbr;
}

// ---------------------------------------------------------------------------
// MBR / SBR (format.c)
// ---------------------------------------------------------------------------

bool writeMbr(int diskFd, const BootSetup& s, QString* error)
{
	const bool needsMasquerading = s.isImage() && s.img->hasWinPE() && !s.img->usesMinint;
	MsSysFile f(diskFd, 0, s.sectorSize);
	const QString usingMsg = "Using %1 MBR";
	bool r = false;

	if (s.sectorSize < 512) {
		*error = "Sector size is too small";
		return false;
	}
	if (s.partitionScheme == PS_GPT) {
		// Add a notice with a protective MBR
		proto::log(usingMsg.arg("isoLX protective"));
		r = write_rufus_msg_mbr(f.fp());
		if (!r)
			*error = "Could not write the protective MBR";
		return r;
	}

	QByteArray mbr(s.sectorSize, 0);
	if (!preadAll(diskFd, mbr.data(), (size_t)mbr.size(), 0)) {
		*error = QStringLiteral("Could not read MBR: %1").arg(strerror(errno));
		return false;
	}
	uint8_t* b = reinterpret_cast<uint8_t*>(mbr.data());
	// Make sure FAT partitions use the LBA types
	switch (s.fs) {
	case FS_FAT16:
		if (b[0x1c2] != 0x0e && b[0x1c2] != 0x04 && b[0x1c2] != 0x06)
			proto::log(QStringLiteral("WARNING: converting a non FAT16 partition to FAT16 LBA: FS type=0x%1").arg(b[0x1c2], 2, 16, QChar('0')));
		b[0x1c2] = 0x0e;
		break;
	case FS_FAT32:
		if (b[0x1c2] != 0x0c && b[0x1c2] != 0x0b)
			proto::log(QStringLiteral("WARNING: converting a non FAT32 partition to FAT32 LBA: FS type=0x%1").arg(b[0x1c2], 2, 16, QChar('0')));
		b[0x1c2] = 0x0c;
		break;
	}
	if (s.bootType != BT_NON_BOOTABLE && s.targetSystem == TT_BIOS) {
		// Set first partition bootable or masquerade as second disk
		b[0x1be] = needsMasquerading ? 0x81 : 0x80;
		proto::log(QStringLiteral("Set bootable USB partition as 0x%1").arg(QString::number(b[0x1be], 16).toUpper()));
	}
	if (!pwriteAll(diskFd, mbr.constData(), (size_t)mbr.size(), 0)) {
		*error = QStringLiteral("Could not write MBR: %1").arg(strerror(errno));
		return false;
	}

	const ImageReport* img = s.isImage() ? s.img : nullptr;
	// What follows is really a case statement with complex conditions listed by order of preference
	if (img && img->hasWindows() && s.allowDualUefiBios && s.targetSystem == TT_BIOS) {
		// goto windows_mbr
	} else if (s.bootType == BT_NON_BOOTABLE || s.targetSystem == TT_UEFI) {
		proto::log(usingMsg.arg("Zeroed"));
		r = write_zero_mbr(f.fp());
		goto done;
	} else if (s.bootType == BT_SYSLINUX_V4 || s.bootType == BT_SYSLINUX_V6 || (img && img->hasSyslinux())) {
		proto::log(usingMsg.arg("Syslinux"));
		r = write_syslinux_mbr(f.fp());
		goto done;
	} else if ((img && img->hasGrub2) || s.bootType == BT_GRUB2) {
		proto::log(usingMsg.arg("Grub 2.0"));
		r = write_grub2_mbr(f.fp());
		goto done;
	} else if ((img && img->hasGrub4dos) || s.bootType == BT_GRUB4DOS) {
		proto::log(usingMsg.arg("Grub4DOS"));
		r = write_grub4dos_mbr(f.fp());
		goto done;
	} else if (s.bootType == BT_REACTOS) {
		proto::log(usingMsg.arg("ReactOS"));
		r = write_reactos_mbr(f.fp());
		goto done;
	} else if (img && img->hasKolibriOS() && isFat(s.fs)) {
		proto::log(usingMsg.arg("KolibriOS"));
		r = write_kolibrios_mbr(f.fp());
		goto done;
	}
	// If everything else failed, fall back to a conventional Windows/isoLX MBR
	if (needsMasquerading || s.useCustomMbr) {
		proto::log(usingMsg.arg("isoLX"));
		r = write_rufus_mbr(f.fp());
	} else {
		proto::log(usingMsg.arg("Windows 7"));
		r = write_win7_mbr(f.fp());
	}
done:
	if (!r)
		*error = "Could not write the master boot record";
	return r;
}

bool writeSbr(int diskFd, const BootSetup& s, QString* error)
{
	enum { SBR_NONE, SBR_GRUB4DOS, SBR_GRUB2, SBR_MSG } sub = SBR_NONE;
	uint64_t brSize = 0x200;
	QByteArray buf;

	int bt = s.bootType;
	// Syslinux has precedence over Grub
	if (s.isImage() && !s.img->hasSyslinux()) {
		if (s.img->hasGrub4dos)
			bt = BT_GRUB4DOS;
		if (s.img->hasGrub2)
			bt = BT_GRUB2;
	}
	if (bt == BT_GRUB4DOS)
		sub = SBR_GRUB4DOS;
	else if (bt == BT_GRUB2)
		sub = SBR_GRUB2;
	// The protective message for GPT
	if (s.bootType != BT_NON_BOOTABLE && s.partitionScheme == PS_GPT)
		sub = SBR_MSG;

	switch (sub) {
	case SBR_GRUB4DOS:
		proto::log("Writing Grub4Dos SBR");
		buf = readBootResource(s, "grub/grldr.mbr", error);
		if (buf.size() <= (int)brSize) {
			*error = "grldr.mbr is either not present or too small";
			return false;
		}
		buf = buf.mid((int)brSize);
		break;
	case SBR_GRUB2:
		if (!s.files.grub2Core.isEmpty()) {
			proto::log("Writing Grub 2.0 SBR (from download)");
			buf = s.files.grub2Core;
		} else {
			proto::log("Writing Grub 2.0 SBR (from embedded)");
			buf = readBootResource(s, "grub2/core.img", error);
			if (buf.isEmpty())
				return false;
		}
		break;
	case SBR_MSG:
		if (s.sectorSize != 512) {
			// The message MBR loads the text from LBA 34, which is inside the GPT entries on 4K drives
			proto::log("Not writing the protective message SBR (sector size is not 512)");
			return true;
		}
		proto::log("Writing protective message SBR");
		brSize = 17 * 1024;  // 34 sectors are reserved for protective MBR + primary GPT
		buf = readBootResource(s, "mbr/msg.txt", error);
		if (buf.isEmpty())
			return false;
		buf = buf.left(4 * 1024);
		break;
	default:
		// No need to write secondary block
		return true;
	}

	// Ensure that we have sufficient space for the SBR
	if (brSize + (uint64_t)buf.size() > s.firstPartOffset) {
		*error = "SBR size is too large - You may need to uncheck 'Add fixes for old BIOSes'.";
		return false;
	}
	MsSysFile f(diskFd, 0, s.sectorSize);
	if (!write_data(f.fp(), brSize, buf.constData(), (uint64_t)buf.size())) {
		*error = "Could not write the secondary boot record";
		return false;
	}
	return true;
}

// ---------------------------------------------------------------------------
// PBR (format.c: WritePBR)
// ---------------------------------------------------------------------------

bool writePbr(int fd, uint64_t volOffset, const BootSetup& s, QString* error)
{
	const ImageReport* img = s.isImage() ? s.img : nullptr;
	const char* name = s.bootType == BT_FREEDOS ? "FreeDOS"
		: s.bootType == BT_REACTOS ? "ReactOS"
		: (img && img->hasKolibriOS()) ? "KolibriOS" : "Standard";
	const QString usingMsg = QStringLiteral("Using %1 %2 partition boot record");
	MsSysFile f(fd, volOffset, s.sectorSize);
	FILE* fp = f.fp();

	switch (s.fs) {
	case FS_FAT16:
		proto::log(usingMsg.arg(name, "FAT16"));
		if (!is_fat_16_fs(fp)) {
			*error = "New volume does not have a FAT16 boot sector - aborting";
			return false;
		}
		proto::log("Confirmed new volume has a FAT16 boot sector");
		if (s.bootType == BT_FREEDOS) {
			if (!write_fat_16_fd_br(fp, 0)) break;
		} else if (s.bootType == BT_REACTOS) {
			if (!write_fat_16_ros_br(fp, 0)) break;
		} else if (img && img->hasKolibriOS()) {
			*error = "FAT16 is not supported for KolibriOS";
			return false;
		} else {
			if (!write_fat_16_br(fp, 0)) break;
		}
		// Disk Drive ID needs to be corrected on XP
		if (!write_partition_physical_disk_drive_id_fat16(fp))
			break;
		return true;
	case FS_FAT32:
		proto::log(usingMsg.arg(name, "FAT32"));
		// Primary boot sector, then the backup at sector 6
		for (int i = 0; i < 2; i++) {
			const char* which = i ? "secondary" : "primary";
			if (!is_fat_32_fs(fp)) {
				*error = QStringLiteral("New volume does not have a %1 FAT32 boot sector - aborting").arg(which);
				return false;
			}
			proto::log(QStringLiteral("Confirmed new volume has a %1 FAT32 boot sector").arg(which));
			proto::log(QStringLiteral("Setting %1 FAT32 boot sector for boot...").arg(which));
			bool ok;
			if (s.bootType == BT_FREEDOS)
				ok = write_fat_32_fd_br(fp, 0);
			else if (s.bootType == BT_REACTOS)
				ok = write_fat_32_ros_br(fp, 0);
			else if (img && img->hasKolibriOS())
				ok = write_fat_32_kos_br(fp, 0);
			else if (img && img->hasBootmgrBios())
				ok = write_fat_32_pe_br(fp, 0);
			else if (img && img->hasWinPE())
				ok = write_fat_32_nt_br(fp, 0);
			else
				ok = write_fat_32_br(fp, 0);
			// Disk Drive ID needs to be corrected on XP
			if (!ok || !write_partition_physical_disk_drive_id_fat32(fp)) {
				*error = "Could not write the FAT32 partition boot record";
				return false;
			}
			f.fake._offset += 6ULL * s.sectorSize;
		}
		return true;
	case FS_NTFS:
		proto::log(usingMsg.arg(name, "NTFS"));
		if (!is_ntfs_fs(fp)) {
			*error = "New volume does not have an NTFS boot sector - aborting";
			return false;
		}
		proto::log("Confirmed new volume has an NTFS boot sector");
		if (!write_ntfs_br(fp))
			break;
		return true;
	case FS_EXT2:
	case FS_EXT3:
	case FS_EXT4:
		return true;
	default:
		*error = QStringLiteral("Unsupported file system for a BIOS boot record (%1)").arg(fsName(s.fs));
		return false;
	}
	*error = "Could not write the partition boot record";
	return false;
}

// ---------------------------------------------------------------------------
// Syslinux (syslinux.c: InstallSyslinux)
// ---------------------------------------------------------------------------

bool syslinuxInstallFiles(const QString& mountDir, const BootSetup& s, QString* error)
{
	const bool v5 = useSyslinuxV5(s);
	const bool fromImage = s.isImage() && s.img->hasSyslinux();
	proto::status(QStringLiteral("Installing Syslinux %1...").arg(fromImage ? s.img->slVersionStr : embeddedSyslinux(v5 ? 1 : 0).str));
	QByteArray sys, bss;
	if (!syslinuxData(s, &sys, &bss, error))
		return false;

	// Create ldlinux.sys followed by the ADV
	syslinux_reset_adv(syslinux_adv);
	QByteArray data = sys;
	data.append(reinterpret_cast<const char*>(syslinux_adv), 2 * ADV_SIZE);
	const QString path = mountDir + "/ldlinux.sys";
	QFile::remove(path);
	if (!writeFile(path, data, error))
		return false;
	if (isFat(s.fs))
		setFatAttributes(path, ATTR_RO | ATTR_SYS | ATTR_HIDDEN);
	proto::log("Successfully wrote 'ldlinux.sys'");

	if (s.bootType == BT_SYSLINUX_V6) {
		if (s.files.ldlinuxC32.isEmpty()) {
			proto::log("Caution: No 'ldlinux.c32' was provided. The target will be missing a required Syslinux file!");
		} else {
			if (!writeFile(mountDir + "/ldlinux.c32", s.files.ldlinuxC32, error))
				return false;
			proto::log("Created 'ldlinux.c32' (from download)");
		}
	} else if (s.isImage() && s.img->hasReactOS() && !s.img->hasSyslinux()) {
		proto::log("Setting up ReactOS...");
		const QByteArray mboot = readBootResource(s, "syslinux/mboot.c32", error);
		if (mboot.isEmpty() || !writeFile(mountDir + "/mboot.c32", mboot, error))
			return false;
		// The syslinux.cfg for ReactOS
		const QByteArray cfg = QStringLiteral("DEFAULT ReactOS\nLABEL ReactOS\n  KERNEL mboot.c32\n  APPEND %1")
			.arg(s.img->reactosPath).toUtf8();
		if (!writeFile(mountDir + "/syslinux.cfg", cfg, error))
			return false;
	}
	return true;
}

bool syslinuxPatchVolume(int fd, uint64_t volOffset, const BootSetup& s, QString* error)
{
	isolx_syslinux_set_sector_size(s.sectorSize);
	const uint32_t ss = s.sectorSize;
	QByteArray sect(ss, 0);
	if (!preadAll(fd, sect.data(), ss, volOffset)) {
		*error = "Could not read the volume boot record";
		return false;
	}
	int slFs = 0;
	if (const char* msg = syslinux_check_bootsect(sect.constData(), &slFs)) {
		*error = QStringLiteral("Syslinux: %1").arg(QString::fromUtf8(msg));
		return false;
	}
	if (slFs != VFAT) {
		*error = "Syslinux: the volume is not FAT";
		return false;
	}
	QByteArray sys, bss;
	if (!syslinuxData(s, &sys, &bss, error))
		return false;
	const int ldlinuxSectors = (int)((sys.size() + 2 * ADV_SIZE + ss - 1) / ss);

	// Map the file
	isolx_volume vol{ fd, volOffset };
	libfat_filesystem* lf = libfat_open(isolx_libfat_readfile, reinterpret_cast<intptr_t>(&vol));
	if (!lf) {
		*error = "Syslinux FAT access error";
		return false;
	}
	const int32_t cluster = libfat_searchdir(lf, 0, "LDLINUX SYS", nullptr);
	std::vector<sector_t> sectors;
	if (cluster > 0) {
		for (libfat_sector_t sec = libfat_clustertosector(lf, cluster); sec && (int)sectors.size() < ldlinuxSectors;
		     sec = libfat_nextsector(lf, sec)) {
			if (sec == (libfat_sector_t)-1)
				break;
			sectors.push_back(sec);
		}
	}
	libfat_close(lf);
	if ((int)sectors.size() < ldlinuxSectors) {
		*error = QStringLiteral("Could not map 'ldlinux.sys' (%1 of %2 sectors)").arg(sectors.size()).arg(ldlinuxSectors);
		return false;
	}

	// Patch ldlinux.sys and the boot sector
	if (!patchSyslinux(&sys, &bss, sectors, s, error))
		return false;
	// Rewrite the file (only the ldlinux.sys part; the ADV that follows is unchanged)
	for (size_t i = 0, done = 0; done < (size_t)sys.size(); i++) {
		const size_t n = std::min<size_t>(ss, (size_t)sys.size() - done);
		if (!pwriteAll(fd, sys.constData() + done, n, volOffset + sectors[i] * ss)) {
			*error = QStringLiteral("Could not rewrite 'ldlinux.sys': %1").arg(strerror(errno));
			return false;
		}
		done += n;
	}
	return syslinuxWriteBootSector(fd, volOffset, bss, s.fs, error);
}

bool syslinuxPatchMounted(const QString& mountDir, const BootSetup& s, QByteArray* patchedBss, QString* error)
{
	isolx_syslinux_set_sector_size(s.sectorSize);
	const uint32_t ss = s.sectorSize;
	QByteArray sys, bss;
	if (!syslinuxData(s, &sys, &bss, error))
		return false;
	const QString path = mountDir + "/ldlinux.sys";
	const int fd = ::open(path.toUtf8().constData(), O_RDWR | O_CLOEXEC);
	if (fd < 0) {
		*error = QStringLiteral("Could not open '%1': %2").arg(path, strerror(errno));
		return false;
	}
	fsync(fd);
	const int ldlinuxSectors = (int)((sys.size() + 2 * ADV_SIZE + ss - 1) / ss);
	std::vector<sector_t> sectors;
	// FIEMAP gives physical byte offsets relative to the file system's device
	std::vector<uint8_t> buf(sizeof(fiemap) + 64 * sizeof(fiemap_extent));
	auto* fm = reinterpret_cast<fiemap*>(buf.data());
	fm->fm_start = 0;
	fm->fm_length = ~0ULL;
	fm->fm_flags = FIEMAP_FLAG_SYNC;
	fm->fm_extent_count = 64;
	if (ioctl(fd, FS_IOC_FIEMAP, fm) == 0) {
		for (uint32_t i = 0; i < fm->fm_mapped_extents && (int)sectors.size() < ldlinuxSectors; i++) {
			const fiemap_extent& e = fm->fm_extents[i];
			if (e.fe_flags & (FIEMAP_EXTENT_UNKNOWN | FIEMAP_EXTENT_ENCODED | FIEMAP_EXTENT_DATA_INLINE | FIEMAP_EXTENT_NOT_ALIGNED)) {
				sectors.clear();
				break;
			}
			for (uint64_t off = 0; off < e.fe_length && (int)sectors.size() < ldlinuxSectors; off += ss)
				sectors.push_back((e.fe_physical + off) / ss);
		}
	}
	if (sectors.empty()) {
		// FIBMAP (fuseblk: ntfs-3g)
		int blksz = 0;
		if (ioctl(fd, FIGETBSZ, &blksz) == 0 && blksz > 0) {
			const int perBlock = blksz / (int)ss;
			for (int b = 0; (int)sectors.size() < ldlinuxSectors; b++) {
				int blk = b;
				if (ioctl(fd, FIBMAP, &blk) != 0 || blk == 0) {
					sectors.clear();
					break;
				}
				for (int k = 0; k < perBlock && (int)sectors.size() < ldlinuxSectors; k++)
					sectors.push_back((sector_t)blk * perBlock + k);
			}
		}
	}
	if ((int)sectors.size() < ldlinuxSectors) {
		::close(fd);
		*error = "Could not map 'ldlinux.sys' on the NTFS volume";
		return false;
	}
	if (!patchSyslinux(&sys, &bss, sectors, s, error)) {
		::close(fd);
		return false;
	}
	const bool ok = pwriteAll(fd, sys.constData(), (size_t)sys.size(), 0) && fsync(fd) == 0;
	::close(fd);
	if (!ok) {
		*error = QStringLiteral("Could not rewrite 'ldlinux.sys': %1").arg(strerror(errno));
		return false;
	}
	*patchedBss = bss;
	return true;
}

bool syslinuxWriteBootSector(int fd, uint64_t volOffset, const QByteArray& patchedBss, int fs, QString* error)
{
	if (patchedBss.size() < 512) {
		*error = "Invalid ldlinux.bss";
		return false;
	}
	QByteArray bssCopy = patchedBss;
	syslinux_ldlinux_buf[1] = reinterpret_cast<uint8_t*>(bssCopy.data());
	syslinux_ldlinux_len[1] = (uint32_t)bssCopy.size();
	QByteArray sect(512, 0);
	bool ok = preadAll(fd, sect.data(), 512, volOffset);
	if (ok) {
		syslinux_make_bootsect(sect.data(), fs == FS_NTFS ? NTFS : VFAT);
		ok = pwriteAll(fd, sect.constData(), 512, volOffset);
	}
	syslinux_ldlinux_buf[1] = nullptr;
	syslinux_ldlinux_len[1] = 0;
	if (!ok) {
		*error = QStringLiteral("Could not write Syslinux boot record: %1").arg(strerror(errno));
		return false;
	}
	proto::log("Successfully wrote Syslinux boot record");
	return true;
}

// ---------------------------------------------------------------------------
// Files
// ---------------------------------------------------------------------------

bool writeSyslinuxCfg(const QString& mountDir, const ImageReport& img, QString* error)
{
	if (!img.hasSyslinux() || img.cfgPath.isEmpty())
		return true;
	// The image may have a /syslinux.cfg already (name case varies on FAT)
	QString existing;
	for (const QString& n : QDir(mountDir).entryList(QDir::Files))
		if (n.compare("syslinux.cfg", Qt::CaseInsensitive) == 0)
			existing = mountDir + "/" + n;
	const bool needsOverwrite = img.cfgPath.compare("/boot/i386/loader/isolinux.cfg", Qt::CaseInsensitive) == 0 ||
	                            img.cfgPath.compare("/boot/x86_64/loader/isolinux.cfg", Qt::CaseInsensitive) == 0;
	if (!existing.isEmpty() && needsOverwrite) {
		const QString org = mountDir + "/syslinux.org";
		proto::log(QStringLiteral("Renaming: %1 ➔ %2").arg(existing, org));
		QFile::rename(existing, org);
		existing.clear();
	}
	if (!existing.isEmpty())
		return true;
	// No "/syslinux.cfg" => create a new one that points to the image's config
	QByteArray cfg = "DEFAULT loadconfig\n\nLABEL loadconfig\n  CONFIG " + img.cfgPath.toUtf8() + "\n";
	const int i = img.cfgPath.lastIndexOf('/');
	if (i > 0)
		cfg += "  APPEND " + img.cfgPath.left(i).toUtf8() + "/\n";
	if (!writeFile(mountDir + "/syslinux.cfg", cfg, error)) {
		*error = "Unable to create syslinux.cfg - booting from USB will not work";
		return false;
	}
	proto::log(QStringLiteral("Created: %1/syslinux.cfg → %2").arg(mountDir, img.cfgPath));
	return true;
}

bool installFreeDos(const QString& mountDir, const BootSetup& s, QString* error)
{
	static const char* const kFiles[] = { "COMMAND.COM", "KERNEL.SYS", "DISPLAY.EXE", "KEYB.EXE",
		"MODE.COM", "KEYBOARD.SYS", "KEYBRD2.SYS", "KEYBRD3.SYS", "KEYBRD4.SYS", "EGA.CPX",
		"EGA2.CPX", "EGA3.CPX", "EGA4.CPX", "EGA5.CPX", "EGA6.CPX",
		"EGA7.CPX", "EGA8.CPX", "EGA9.CPX", "EGA10.CPX", "EGA11.CPX",
		"EGA12.CPX", "EGA13.CPX", "EGA14.CPX", "EGA15.CPX", "EGA16.CPX",
		"EGA17.CPX", "EGA18.CPX" };
	proto::status("Copying DOS files...");
	// Reduce the visible mess by placing all the locale files into a subdir
	const QString locale = mountDir + "/LOCALE";
	QDir().mkpath(locale);
	for (size_t i = 0; i < std::size(kFiles); i++) {
		const QByteArray d = readBootResource(s, QStringLiteral("freedos/%1").arg(kFiles[i]), error);
		if (d.isEmpty())
			return false;
		const QString dst = (i < 2 ? mountDir : locale) + "/" + kFiles[i];
		if (!writeFile(dst, d, error))
			return false;
		if (i < 2 && isFat(s.fs))
			setFatAttributes(dst, ATTR_HIDDEN | ATTR_SYS);
		proto::log(QStringLiteral("Successfully wrote '%1' (%2 bytes)").arg(dst).arg(d.size()));
	}
	DosLocale loc;
	loc.keyboard = s.dosKeyboard;
	loc.codepage = s.dosCodepage;
	QByteArray config, autoexec;
	QString log;
	makeDosLocaleFiles(loc, &config, &autoexec, &log);
	proto::log(log);
	if (!config.isEmpty()) {
		if (!writeFile(mountDir + "/CONFIG.SYS", config, error))
			return false;
		proto::log("Successfully wrote 'CONFIG.SYS'");
	}
	if (!writeFile(mountDir + "/AUTOEXEC.BAT", autoexec, error))
		return false;
	proto::log("Successfully wrote 'AUTOEXEC.BAT'");
	return true;
}

bool installGrub4dos(const QString& mountDir, const BootSetup& s, QString* error)
{
	if (s.files.grldr.isEmpty()) {
		proto::log("Caution: no 'grldr' was provided. Copy it to the drive before booting it.");
		return true;
	}
	if (!writeFile(mountDir + "/grldr", s.files.grldr, error))
		return false;
	proto::log("Installing: grldr (Grub4DOS loader)");
	return true;
}

}  // namespace isolx
