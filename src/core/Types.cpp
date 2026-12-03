/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "core/Types.h"
#include "core/Util.h"

namespace isolx {

static const char* const kFsNames[FS_MAX] = {
	"FAT", "FAT32", "NTFS", "UDF", "exFAT", "ReFS", "ext2", "ext3", "ext4",
};

const char* bootTypeName(int bt)
{
	switch (bt) {
	case BT_NON_BOOTABLE: return "Non bootable";
	case BT_MSDOS: return "MS-DOS";
	case BT_FREEDOS: return "FreeDOS";
	case BT_IMAGE: return "Disk or ISO image";
	case BT_SYSLINUX_V4: return "Syslinux 4";
	case BT_SYSLINUX_V6: return "Syslinux 6";
	case BT_REACTOS: return "ReactOS";
	case BT_GRUB4DOS: return "Grub4DOS";
	case BT_GRUB2: return "GRUB 2";
	case BT_UEFI_NTFS: return "UEFI:NTFS";
	default: return "Unknown";
	}
}

const char* fsName(int fs)
{
	return (fs >= 0 && fs < FS_MAX) ? kFsNames[fs] : "Unknown";
}

int fsFromName(const QString& n)
{
	for (int i = 0; i < FS_MAX; i++)
		if (n.compare(QLatin1String(kFsNames[i]), Qt::CaseInsensitive) == 0)
			return i;
	return FS_UNKNOWN;
}

QString ImageReport::summary() const
{
	QStringList s;
	auto yn = [](bool b) { return b ? QStringLiteral("Yes") : QStringLiteral("No"); };
	s << QStringLiteral("  Size: %1 (Projected)").arg(formatSize(projectedSize ? projectedSize : imageSize));
	if (isIso) {
		s << QStringLiteral("  Has a >4GB file: %1").arg(has4GBFile ? (has4GBFile == 0x11 ? "Yes (splittable install.wim)" : "Yes") : "No");
		s << QStringLiteral("  Uses: %1").arg(isUdf ? "UDF" : "ISO9660");
		if (hasSyslinux())
			s << QStringLiteral("  Uses: Syslinux/Isolinux %1").arg(slVersionStr + slVersionExt);
		if (hasGrub2)
			s << QStringLiteral("  Uses: GRUB2 %1").arg(grub2Version);
		if (hasGrub4dos)
			s << QStringLiteral("  Uses: Grub4DOS");
		if (hasBootmgr)
			s << QStringLiteral("  Uses: Bootmgr (BIOS)");
		if (hasBootmgrEfi)
			s << QStringLiteral("  Uses: Bootmgr (UEFI)");
		if (hasRegularEfi())
			s << QStringLiteral("  Uses: EFI");
		if (hasEfiImg())
			s << QStringLiteral("  EFI image: %1").arg(efiImgPath);
		if (hasWininst())
			s << QStringLiteral("  Uses: Install.wim/esd (%1)").arg(wininstPaths.join(", "));
		if (winVersion.isValid())
			s << QStringLiteral("  Windows version: %1%2 (Build %3.%4), %5 edition%6").arg(winVersion.major)
				.arg(winVersion.minor ? QStringLiteral(".%1").arg(winVersion.minor) : QString())
				.arg(winVersion.build).arg(winVersion.revision).arg(wimImages.size()).arg(wimImages.size() == 1 ? "" : "s");
		if (hasWinPE())
			s << QStringLiteral("  Uses: WinPE");
		if (hasReactOS())
			s << QStringLiteral("  Uses: ReactOS");
		if (hasKolibrios)
			s << QStringLiteral("  Uses: KolibriOS");
		if (usesCasper)
			s << QStringLiteral("  Uses: Casper (persistence capable)");
		if (hasSymlinks)
			s << QStringLiteral("  Note: This ISO uses symbolic links");
		if (hasLongFilename)
			s << QStringLiteral("  Note: This ISO has file names longer than 64 characters");
	}
	s << QStringLiteral("  Can be written in DD mode: %1").arg(yn(isDDBootable()));
	if (isDDOnly())
		s << QStringLiteral("  Note: This image can only be written in DD mode");
	return s.join('\n');
}

}  // namespace isolx
