/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2025 Pete Batard (Rufus rufus.c: option selection logic)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "core/Rules.h"
#include "core/Util.h"

namespace isolx {

std::vector<int> allowedPartitionSchemes(const RulesContext& c, int* preferred)
{
	//                     MBR,  GPT,  SFD
	bool allowed[3] = { true, true, false };
	std::vector<int> out;
	if (!c.hasDevice) {
		*preferred = -1;
		return out;
	}
	const ImageReport* img = c.image;
	switch (c.bootType) {
	case BT_NON_BOOTABLE:
		allowed[PS_SFD] = true;
		break;
	case BT_IMAGE:
		if (!img)
			break;
		if (!img->isEfiBootable()) {
			allowed[PS_GPT] = false;
			break;
		}
		if (img->isBiosBootable()) {
			if (img->hasSyslinux() && (img->slVersion >> 8) < 5 && img->has4GBFile && !img->hasBootmgrAny() &&
			    !img->hasWinPE() && !img->hasGrub())
				allowed[PS_MBR] = false;
		}
		break;
	case BT_MSDOS: case BT_FREEDOS: case BT_SYSLINUX_V4: case BT_SYSLINUX_V6:
	case BT_REACTOS: case BT_GRUB4DOS: case BT_GRUB2:
		allowed[PS_GPT] = false;
		break;
	default:
		break;
	}

	int selected = c.selectedPartitionScheme;
	// Override partition type selection to GPT for drives larger than 2TB
	if (c.diskSize > 2 * TB)
		selected = PS_GPT;
	int pref = (c.currentPtType == "gpt") ? PS_GPT : PS_MBR;
	for (int i = 0; i < 3; i++)
		if (allowed[i])
			out.push_back(i);
	if (c.bootType == BT_NON_BOOTABLE)
		pref = (selected >= 0) ? selected : PS_MBR;
	else if (c.bootType == BT_UEFI_NTFS)
		pref = (selected >= 0) ? selected : PS_GPT;
	else if (c.bootType == BT_IMAGE && img && (img->isIso || img->isWindowsImg)) {
		if (img->hasWindows() && img->hasEfi)
			pref = c.allowDualUefiBios ? PS_MBR : ((selected >= 0) ? selected : PS_GPT);
		if (img->isDDBootable())
			pref = (selected >= 0) ? selected : PS_MBR;
	}
	bool found = false;
	for (int s : out)
		if (s == pref)
			found = true;
	*preferred = found ? pref : (out.empty() ? -1 : out.front());
	return out;
}

std::vector<TargetEntry> allowedTargetSystems(const RulesContext& c, int pt)
{
	//                  BIOS, UEFI, DUAL
	bool allowed[3] = { true, true, false };
	std::vector<TargetEntry> out;
	if (!c.hasDevice)
		return out;
	const ImageReport* img = c.image;
	switch (c.bootType) {
	case BT_NON_BOOTABLE:
		allowed[0] = false;
		allowed[1] = false;
		allowed[2] = true;
		break;
	case BT_IMAGE:
		if (!img)
			break;
		if (!img->isEfiBootable()) {
			allowed[1] = false;
			break;
		}
		if (img->isBiosBootable()) {
			if (!img->hasWindows() || c.allowDualUefiBios || c.windowsToGo) {
				allowed[0] = false;
				allowed[1] = true;
				allowed[2] = true;
			}
		} else {
			allowed[0] = false;
		}
		break;
	case BT_MSDOS: case BT_FREEDOS: case BT_SYSLINUX_V4: case BT_SYSLINUX_V6:
	case BT_REACTOS: case BT_GRUB4DOS: case BT_GRUB2:
		allowed[1] = false;
		break;
	case BT_UEFI_NTFS:
		allowed[0] = false;
		break;
	default:
		break;
	}
	if (allowed[0] && pt != PS_GPT)
		out.push_back({ TT_BIOS, false, QStringLiteral("BIOS (or UEFI-CSM)") });
	if (allowed[1] && !(pt == PS_MBR && c.bootType == BT_IMAGE && img && img->isBiosBootable() && img->isEfiBootable()))
		out.push_back({ TT_UEFI, false, QStringLiteral("UEFI (non CSM)") });
	if (allowed[2] && (pt != PS_GPT || c.bootType == BT_NON_BOOTABLE))
		out.push_back({ TT_BIOS, true, QStringLiteral("BIOS or UEFI") });
	return out;
}

std::array<ClusterSizeInfo, FS_MAX> clusterSizes(const RulesContext& c)
{
	std::array<ClusterSizeInfo, FS_MAX> cs{};
	const uint64_t size = c.diskSize;

	// FAT16
	if (size < 4 * GB) {
		cs[FS_FAT16].allowed = 0x00001E00;
		for (uint64_t i = 32; i <= 4096; i <<= 1) {  // 8 MB -> 4 GB
			if (size < i * MB) {
				cs[FS_FAT16].def = 16 * (uint32_t)i;
				break;
			}
			cs[FS_FAT16].allowed <<= 1;
		}
		cs[FS_FAT16].allowed &= 0x0001FE00;
	}

	// FAT32 (mkfs.fat creates FAT32 above 32 GB without trouble, as fat32format does for Rufus)
	if (size >= 32 * MB && size < MAX_FAT32_SIZE) {
		cs[FS_FAT32].allowed = 0x000001F8;
		for (uint64_t i = 32; i <= 32 * 1024; i <<= 1) {  // 32 MB -> 32 GB
			if ((double)size < (double)(i * MB) * FAT32_CLUSTER_THRESHOLD) {
				cs[FS_FAT32].def = 8 * (uint32_t)i;
				break;
			}
			cs[FS_FAT32].allowed <<= 1;
		}
		cs[FS_FAT32].allowed &= 0x0001FE00;
		if (size >= 256 * MB && size < 32 * GB) {
			for (uint64_t i = 8; i <= 32; i <<= 1) {  // 256 MB -> 32 GB
				if ((double)size < (double)(i * GB) * FAT32_CLUSTER_THRESHOLD) {
					cs[FS_FAT32].def = (uint32_t)(i / 2) * (uint32_t)KB;
					break;
				}
			}
		}
		if (size >= 32 * GB) {
			cs[FS_FAT32].allowed &= 0x0001C000;
			cs[FS_FAT32].def = 0x00008000;
		}
	}

	if (size < 256 * TB) {
		// NTFS
		cs[FS_NTFS].allowed = 0x0001F000;
		for (uint64_t i = 16; i <= 256; i <<= 1) {
			if (size < i * TB) {
				cs[FS_NTFS].def = (uint32_t)(i / 4) * (uint32_t)KB;
				break;
			}
		}
		// exFAT
		cs[FS_EXFAT].allowed = 0x03FFFE00;
		if (size < 256 * MB)
			cs[FS_EXFAT].def = 4 * KB;
		else if (size < 32 * GB)
			cs[FS_EXFAT].def = 32 * KB;
		else
			cs[FS_EXFAT].def = 128 * KB;
		// UDF
		cs[FS_UDF].allowed = SINGLE_CLUSTERSIZE_DEFAULT;
		cs[FS_UDF].def = 1;
		// ext2/ext3 in advanced mode; ext4 too on Linux, where it is native
		if (size >= MIN_EXT_SIZE) {
			for (int fs : { FS_EXT2, FS_EXT3, FS_EXT4 }) {
				if (fs != FS_EXT4 && !c.advancedFormat)
					continue;
				cs[fs].allowed = SINGLE_CLUSTERSIZE_DEFAULT;
				cs[fs].def = 1;
			}
		}
		// ReFS: not creatable on Linux
	}

	for (auto& ci : cs) {
		// Remove all cluster sizes that are below the sector size
		if (ci.allowed != SINGLE_CLUSTERSIZE_DEFAULT && ci.allowed != 0) {
			ci.allowed &= ~(c.sectorSize - 1);
			if ((ci.def & ci.allowed) == 0)
				ci.def = ci.allowed & (~ci.allowed + 1);  // rightmost bit
		}
	}
	return cs;
}

static std::array<bool, FS_MAX> allowedFsForBoot(const RulesContext& c, int targetSystem)
{
	std::array<bool, FS_MAX> a{};
	if (!c.hasDevice)
		return a;
	const ImageReport* img = c.image;
	switch (c.bootType) {
	case BT_NON_BOOTABLE:
		a.fill(true);
		break;
	case BT_MSDOS:
	case BT_FREEDOS:
		a[FS_FAT16] = a[FS_FAT32] = true;
		break;
	case BT_IMAGE:
		if (!img || !img->hasNtfslessGrub())
			a[FS_NTFS] = true;
		if (img && !img->isFat32Compat(c.allowDualUefiBios) && a[FS_NTFS])
			break;
		if (!img || !img->hasWindows() || targetSystem != TT_BIOS || c.allowDualUefiBios) {
			if (!img || !img->hasWinToGo() || !c.windowsToGo)
				a[FS_FAT16] = a[FS_FAT32] = true;
		}
		break;
	case BT_GRUB2:
		a[FS_EXT2] = a[FS_EXT3] = a[FS_EXT4] = true;
		[[fallthrough]];
	case BT_SYSLINUX_V6:
	case BT_GRUB4DOS:
		a[FS_NTFS] = true;
		[[fallthrough]];
	case BT_SYSLINUX_V4:
	case BT_REACTOS:
		a[FS_FAT16] = a[FS_FAT32] = true;
		break;
	case BT_UEFI_NTFS:
		a[FS_NTFS] = a[FS_EXFAT] = true;
		break;
	default:
		break;
	}
	return a;
}

std::vector<int> allowedFileSystems(const RulesContext& c, int targetSystem, int* defaultFs)
{
	std::vector<int> out;
	*defaultFs = FS_UNKNOWN;
	const auto cs = clusterSizes(c);
	const auto allowed = allowedFsForBoot(c, targetSystem);
	for (int fs = 0; fs < FS_MAX; fs++) {
		if (cs[fs].allowed == 0)
			continue;
		if (*defaultFs == FS_UNKNOWN && allowed[fs] && (c.availableFsMask & (1u << fs)))
			*defaultFs = fs;
		if (allowed[fs] && (c.availableFsMask & (1u << fs)))
			out.push_back(fs);
	}
	return out;
}

int preferredFsForImage(const RulesContext& c, int targetSystem, const std::vector<int>& offered)
{
	const ImageReport* img = c.image;
	if (!img)
		return FS_UNKNOWN;
	uint32_t mask = 0;
	for (int fs : offered)
		mask |= 1u << fs;
	int preferred = FS_UNKNOWN;
	if (img->hasSyslinux() || img->hasReactOS() || img->hasKolibriOS() ||
	    (img->isEfiBootable() && targetSystem == TT_UEFI && !c.windowsToGo && !img->has4GBFile)) {
		if (mask & (1u << FS_FAT32))
			preferred = FS_FAT32;
		else if ((mask & (1u << FS_FAT16)) && !img->hasKolibriOS())
			preferred = FS_FAT16;
	} else if (c.windowsToGo || img->hasBootmgrAny() || img->hasWinPE()) {
		if ((mask & (1u << FS_FAT32)) && !img->has4GBFile && c.allowDualUefiBios)
			preferred = FS_FAT32;
		else if (mask & (1u << FS_NTFS))
			preferred = FS_NTFS;
	}
	// Images that only fit on NTFS
	if (preferred == FS_UNKNOWN && !img->isFat32Compat(c.allowDualUefiBios) && (mask & (1u << FS_NTFS)))
		preferred = FS_NTFS;
	return preferred;
}

std::vector<uint32_t> clusterSizeList(const ClusterSizeInfo& info, int* defaultIndex)
{
	std::vector<uint32_t> out;
	*defaultIndex = 0;
	if (info.allowed == SINGLE_CLUSTERSIZE_DEFAULT) {
		out.push_back(0);  // "Default"
		return out;
	}
	for (uint32_t j = 0x100; j < 0x10000000; j <<= 1) {
		if (j & info.allowed) {
			if (j == info.def)
				*defaultIndex = (int)out.size();
			out.push_back(j);
		}
	}
	return out;
}

PersistenceScale persistenceScale(uint64_t diskSize, uint64_t projectedSize, uint64_t size, int unit)
{
	PersistenceScale s;
	const uint64_t reserved = projectedSize * 110 / 100;  // PROJECTED_SIZE_RATIO
	uint64_t max = diskSize > reserved ? diskSize - reserved : 0;
	s.size = std::min(size, max);
	// A unit becomes the default once the drive holds more than 7 of it, and a unit is
	// only offered when the drive is at least twice its size
	int proposed = 0;
	uint64_t base = MB;
	s.units = 0;
	for (int i = 0; i < 3; i++) {
		s.units++;
		if (diskSize > 7 * base)
			proposed = i;
		base *= 1024;
		if (diskSize < 2 * base)
			break;
	}
	s.unit = (unit < 0 || unit >= s.units) ? proposed : unit;
	uint64_t pos = s.size;
	if (pos != 0 && pos < kMinExtSize)
		pos = kMinExtSize;
	pos /= MB;
	max /= MB;
	for (int i = 0; i < s.unit; i++) {
		pos /= 1024;
		max /= 1024;
	}
	s.pos = pos;
	s.max = max;
	return s;
}

uint64_t persistenceBytes(uint64_t pos, int unit)
{
	uint64_t b = pos * MB;
	for (int i = 0; i < unit; i++)
		b *= 1024;
	return b;
}

uint8_t extraPartitions(const RulesContext& c, int fs, int targetSystem, bool ddMode, uint64_t persistenceSize)
{
	uint8_t xp = 0;
	const ImageReport* img = c.image;
	if (c.bootType == BT_IMAGE && img && !ddMode && img->hasPersistence() && persistenceSize)
		xp |= XP_PERSISTENCE;
	if (c.windowsToGo && targetSystem == TT_UEFI)
		xp |= XP_ESP | XP_MSR;
	else if ((c.bootType == BT_IMAGE && img && !ddMode && img->isEfiBootable() && (fs == FS_NTFS || fs == FS_EXFAT)) ||
	         c.bootType == BT_UEFI_NTFS) {
		xp |= XP_UEFI_NTFS;
		if (c.bootType == BT_IMAGE && img->hasBootmgrBios() && !c.windowsToGo && targetSystem == TT_BIOS &&
		    !c.allowDualUefiBios)
			xp &= (uint8_t)~XP_UEFI_NTFS;
	}
	return xp;
}

bool oldBiosFixesApplicable(const RulesContext& c, int pt, int targetSystem)
{
	if (pt != PS_MBR || targetSystem != TT_BIOS || c.bootType == BT_NON_BOOTABLE)
		return false;
	if (c.bootType == BT_IMAGE && c.image && (!c.image->isBiosBootable() || c.image->isDDOnly()))
		return false;
	return true;
}

QString mkfsTool(int fs)
{
	switch (fs) {
	case FS_FAT16: case FS_FAT32: return "mkfs.fat";
	case FS_NTFS: return "mkfs.ntfs";
	case FS_UDF: return "mkudffs";
	case FS_EXFAT: return "mkfs.exfat";
	case FS_EXT2: return "mkfs.ext2";
	case FS_EXT3: return "mkfs.ext3";
	case FS_EXT4: return "mkfs.ext4";
	default: return QString();
	}
}

uint32_t detectAvailableFileSystems(QStringList* missing)
{
	uint32_t mask = 0;
	for (int fs = 0; fs < FS_MAX; fs++) {
		QString tool = mkfsTool(fs);
		if (tool.isEmpty())
			continue;
		QString path = findTool(tool);
		if (path.isEmpty() && (fs == FS_FAT16 || fs == FS_FAT32))
			path = findTool("mkfs.vfat");
		if (!path.isEmpty())
			mask |= 1u << fs;
		else if (missing && !missing->contains(tool))
			missing->append(tool);
	}
	return mask;
}

}  // namespace isolx
