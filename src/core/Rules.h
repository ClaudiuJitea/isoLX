/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2025 Pete Batard (Rufus rufus.c: option selection logic)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The rules that decide which partition schemes, target systems, file systems
 * and cluster sizes are offered for a drive, boot selection and image. Ported
 * from SetPartitionSchemeAndTargetSystem(), SetFileSystemAndClusterSize(),
 * SetAllowedFileSystems() and SetFSFromISO() in rufus.c, without any UI code.
 */
#pragma once

#include "core/Types.h"

#include <array>
#include <vector>

namespace isolx {

struct RulesContext {
	bool hasDevice = false;
	uint64_t diskSize = 0;
	uint32_t sectorSize = 512;
	QString currentPtType;      // "dos", "gpt" or "" (from the device), preselects the scheme
	int bootType = BT_IMAGE;
	const ImageReport* image = nullptr;  // null when no image is selected
	bool advancedFormat = false;    // ext2/3 offered in advanced mode (Rufus)
	bool allowDualUefiBios = false; // Alt+E in Rufus
	bool windowsToGo = false;       // Image option = Windows To Go
	int selectedPartitionScheme = -1;  // last user choice, -1 if none
	uint32_t availableFsMask = 0xFFFF; // bit per FsType we have a mkfs tool for
};

struct ClusterSizeInfo {
	uint32_t allowed = 0;  // bit mask of allowed sizes (bytes)
	uint32_t def = 0;      // default size (bytes); SINGLE_CLUSTERSIZE_DEFAULT -> "Default"
};

struct TargetEntry {
	int target;      // TT_BIOS / TT_UEFI
	bool dual;       // "BIOS or UEFI"
	QString label;
};

// Partition schemes offered (MBR/GPT/SFD) and the preferred one
std::vector<int> allowedPartitionSchemes(const RulesContext& c, int* preferred);
// Target systems offered for a partition scheme. The first is the default.
std::vector<TargetEntry> allowedTargetSystems(const RulesContext& c, int partitionScheme);
// Cluster size information for every file system (port of SetFileSystemAndClusterSize)
std::array<ClusterSizeInfo, FS_MAX> clusterSizes(const RulesContext& c);
// File systems offered, in order. *defaultFs: the first one Rufus marks "(Default)".
std::vector<int> allowedFileSystems(const RulesContext& c, int targetSystem, int* defaultFs);
// Preferred file system for the selected image (port of SetFSFromISO), or FS_UNKNOWN
int preferredFsForImage(const RulesContext& c, int targetSystem, const std::vector<int>& offered);
// Cluster sizes as a list of byte values; *defaultIndex receives the default's index
std::vector<uint32_t> clusterSizeList(const ClusterSizeInfo& info, int* defaultIndex);
// Extra partitions needed (port of the start of FormatThread)
// Persistence slider (Rufus SetPersistenceSize): units are MB, GB, TB (1024 multiples)
constexpr uint64_t kMinExtSize = 256ull * 1024 * 1024;  // MIN_EXT_SIZE
struct PersistenceScale {
	int units = 1;          // how many units to offer (MB, GB, TB)
	int unit = 0;           // the unit to use
	uint64_t max = 0;       // slider maximum, in units
	uint64_t pos = 0;       // slider position, in units
	uint64_t size = 0;      // the clamped size, in bytes
};
// unit < 0: propose one. 'size' is clamped to the drive minus 110% of the projected size.
PersistenceScale persistenceScale(uint64_t diskSize, uint64_t projectedSize, uint64_t size, int unit);
// Bytes for a position in a unit
uint64_t persistenceBytes(uint64_t pos, int unit);

uint8_t extraPartitions(const RulesContext& c, int fs, int targetSystem, bool ddMode, uint64_t persistenceSize);
// Whether Rufus offers its fixes for old BIOSes: an MBR drive that boots with a BIOS
bool oldBiosFixesApplicable(const RulesContext& c, int partitionScheme, int targetSystem);
// Mask of file systems we can create, from the mkfs tools found on this system
uint32_t detectAvailableFileSystems(QStringList* missing = nullptr);
// mkfs tool name for a file system
QString mkfsTool(int fs);

}  // namespace isolx
