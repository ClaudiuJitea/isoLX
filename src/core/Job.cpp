/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "core/Job.h"
#include "core/Unattend.h"
#include "core/BadBlocks.h"
#include "core/Util.h"

#include <QRegularExpression>
#include <QStringList>

namespace isolx {

static const char* modeName(Job::Mode m)
{
	switch (m) {
	case Job::Mode::Format: return "format";
	case Job::Mode::IsoExtract: return "iso";
	case Job::Mode::DDImage: return "dd";
	case Job::Mode::SaveImage: return "save";
	}
	return "format";
}

QJsonObject Job::toJson() const
{
	QJsonObject o;
	o["version"] = 1;
	o["mode"] = modeName(mode);
	o["device"] = device;
	o["expectedSize"] = QString::number(expectedSize);
	o["partitionScheme"] = partitionScheme;
	o["targetSystem"] = targetSystem;
	o["dualBiosUefi"] = dualBiosUefi;
	o["fs"] = fs;
	o["clusterSize"] = (qint64)clusterSize;
	o["label"] = label;
	o["quickFormat"] = quickFormat;
	o["bootType"] = bootType;
	o["imagePath"] = imagePath;
	o["compression"] = compression;
	o["extraPartitions"] = extraPartitions;
	o["zeroDrive"] = zeroDrive;
	o["verbose"] = verbose;
	o["allowDualUefiBios"] = allowDualUefiBios;
	o["useCustomMbr"] = useCustomMbr;
	o["ldlinuxSys"] = ldlinuxSys;
	o["ldlinuxBss"] = ldlinuxBss;
	o["ldlinuxC32"] = ldlinuxC32;
	o["grub2Core"] = grub2Core;
	o["grldr"] = grldr;
	o["dosKeyboard"] = dosKeyboard;
	o["dosCodepage"] = dosCodepage;
	o["checkBadBlocks"] = checkBadBlocks;
	o["badBlocksType"] = badBlocksType;
	o["detectFakes"] = detectFakes;
	o["saveFormat"] = saveFormat;
	o["unattendFlags"] = unattendFlags;
	o["unattendXml"] = unattendXml;
	o["validateMd5"] = validateMd5;
	o["persistenceSize"] = QString::number(persistenceSize);
	o["verifyWrite"] = verifyWrite;
	o["extendedLabel"] = extendedLabel;
	o["oldBiosFixes"] = oldBiosFixes;
	o["winToGoIndex"] = winToGoIndex;
	o["ejectWhenDone"] = ejectWhenDone;
	return o;
}

bool Job::fromJson(const QJsonObject& o, Job* j, QString* error)
{
	if (o["version"].toInt() != 1) {
		*error = "Unsupported job version";
		return false;
	}
	const QString m = o["mode"].toString();
	if (m == "format") j->mode = Mode::Format;
	else if (m == "iso") j->mode = Mode::IsoExtract;
	else if (m == "dd") j->mode = Mode::DDImage;
	else if (m == "save") j->mode = Mode::SaveImage;
	else {
		*error = "Unknown job mode '" + m + "'";
		return false;
	}
	j->device = o["device"].toString();
	j->expectedSize = o["expectedSize"].toString().toULongLong();
	j->partitionScheme = o["partitionScheme"].toInt(PS_MBR);
	j->targetSystem = o["targetSystem"].toInt(TT_BIOS);
	j->dualBiosUefi = o["dualBiosUefi"].toBool();
	j->fs = o["fs"].toInt(FS_FAT32);
	j->clusterSize = (uint32_t)o["clusterSize"].toInteger();
	j->label = o["label"].toString();
	j->quickFormat = o["quickFormat"].toBool(true);
	j->bootType = o["bootType"].toInt(BT_NON_BOOTABLE);
	j->imagePath = o["imagePath"].toString();
	j->compression = o["compression"].toString();
	j->extraPartitions = (uint8_t)o["extraPartitions"].toInt();
	j->zeroDrive = o["zeroDrive"].toBool();
	j->verbose = o["verbose"].toBool();
	j->allowDualUefiBios = o["allowDualUefiBios"].toBool();
	j->useCustomMbr = o["useCustomMbr"].toBool(true);
	j->ldlinuxSys = o["ldlinuxSys"].toString();
	j->ldlinuxBss = o["ldlinuxBss"].toString();
	j->ldlinuxC32 = o["ldlinuxC32"].toString();
	j->grub2Core = o["grub2Core"].toString();
	j->grldr = o["grldr"].toString();
	j->dosKeyboard = o["dosKeyboard"].toString("us");
	j->dosCodepage = o["dosCodepage"].toInt(437);
	j->checkBadBlocks = o["checkBadBlocks"].toBool();
	j->badBlocksType = o["badBlocksType"].toInt();
	j->detectFakes = o["detectFakes"].toBool(true);
	j->saveFormat = o["saveFormat"].toString();
	j->unattendFlags = o["unattendFlags"].toInt();
	j->unattendXml = o["unattendXml"].toString();
	j->validateMd5 = o["validateMd5"].toBool();
	j->persistenceSize = o["persistenceSize"].toString().toULongLong();
	j->verifyWrite = o["verifyWrite"].toBool();
	j->extendedLabel = o["extendedLabel"].toBool();
	j->oldBiosFixes = o["oldBiosFixes"].toBool();
	j->winToGoIndex = o["winToGoIndex"].toInt();
	j->ejectWhenDone = o["ejectWhenDone"].toBool();

	if (!j->device.startsWith("/dev/") || j->device.contains("..")) {
		*error = "Invalid device path";
		return false;
	}
	if (j->fs < 0 || j->fs >= FS_MAX) {
		*error = "Invalid file system";
		return false;
	}
	if (j->partitionScheme < PS_MBR || j->partitionScheme > PS_SFD) {
		*error = "Invalid partition scheme";
		return false;
	}
	if (j->bootType < BT_NON_BOOTABLE || j->bootType >= BT_MAX || j->bootType == BT_MSDOS) {
		*error = "Invalid boot selection";
		return false;
	}
	if (j->mode == Mode::SaveImage) {
		if (j->saveFormat != "img" && j->saveFormat != "vhd" && j->saveFormat != "vhdx") {
			*error = "Invalid image format";
			return false;
		}
		if (!j->imagePath.startsWith('/')) {
			*error = "The image path must be absolute";
			return false;
		}
		if (j->checkBadBlocks || j->zeroDrive) {
			*error = "Saving a drive never writes to it";
			return false;
		}
	} else if ((j->bootType == BT_IMAGE) != (j->mode != Mode::Format)) {
		*error = "Boot selection and mode don't match";
		return false;
	}
	if ((j->unattendFlags != 0 || j->validateMd5) && j->mode != Mode::IsoExtract) {
		*error = "Windows options and media validation only apply to ISO images";
		return false;
	}
	if ((j->unattendFlags & ~(UNATTEND_FULL_MASK | UNATTEND_WINDOWS_TO_GO)) != 0 ||
	    j->unattendXml.size() > 1024 * 1024 || (j->unattendFlags != 0) != !j->unattendXml.isEmpty()) {
		*error = "Invalid Windows User Experience options";
		return false;
	}
	if (j->persistenceSize != 0) {
		if (j->mode != Mode::IsoExtract || j->partitionScheme == PS_SFD) {
			*error = "A persistence partition needs ISO mode and a partition table";
			return false;
		}
		if (j->persistenceSize < 256ull * 1024 * 1024 || (j->expectedSize && j->persistenceSize >= j->expectedSize)) {
			*error = "Invalid persistence partition size";
			return false;
		}
	}
	if (j->verifyWrite && j->mode != Mode::IsoExtract && j->mode != Mode::DDImage) {
		*error = "Only a written image can be verified";
		return false;
	}
	if (j->oldBiosFixes && (j->partitionScheme != PS_MBR || j->mode == Mode::DDImage || j->mode == Mode::SaveImage)) {
		*error = "The fixes for old BIOSes need an MBR partition table";
		return false;
	}
	if (j->winToGoIndex != 0) {
		const bool gpt = j->partitionScheme == PS_GPT && j->targetSystem == TT_UEFI;
		if (j->winToGoIndex < 0 || j->mode != Mode::IsoExtract || j->fs != FS_NTFS || (!gpt && j->partitionScheme != PS_MBR) ||
		    j->persistenceSize != 0 || j->validateMd5) {
			*error = "Invalid Windows To Go options";
			return false;
		}
	}
	if (j->badBlocksType < 0 || j->badBlocksType > 4) {
		*error = "Invalid bad blocks check type";
		return false;
	}
	static const QRegularExpression kbRe("^[a-z]{2}$");
	if (!kbRe.match(j->dosKeyboard).hasMatch() || j->dosCodepage <= 0 || j->dosCodepage > 65535) {
		*error = "Invalid DOS keyboard or codepage";
		return false;
	}
	for (const QString* p : { &j->ldlinuxSys, &j->ldlinuxBss, &j->ldlinuxC32, &j->grub2Core, &j->grldr }) {
		if (!p->isEmpty() && !p->startsWith('/')) {
			*error = "Boot file paths must be absolute";
			return false;
		}
	}
	if (j->ldlinuxSys.isEmpty() != j->ldlinuxBss.isEmpty()) {
		*error = "ldlinux.sys and ldlinux.bss must be given together";
		return false;
	}
	if (j->mode != Mode::Format && j->imagePath.isEmpty()) {
		*error = "No image given";
		return false;
	}
	return true;
}

QString Job::describe() const
{
	static const char* const ps[] = { "MBR", "GPT", "Super Floppy Disk" };
	QStringList s;
	s << QStringLiteral("Device: %1 (%2)").arg(device, formatSize(expectedSize));
	switch (mode) {
	case Mode::DDImage:
		s << QStringLiteral("Mode: write image in DD mode: %1%2").arg(imagePath,
			compression.isEmpty() ? QString() : QStringLiteral(" (%1 compressed)").arg(compression));
		break;
	case Mode::IsoExtract:
		s << QStringLiteral("Mode: extract ISO image: %1").arg(imagePath);
		break;
	case Mode::Format:
		s << QStringLiteral("Mode: format, boot selection: %1").arg(bootTypeName(bootType));
		break;
	case Mode::SaveImage:
		s << QStringLiteral("Mode: save the drive to %1 (%2)").arg(imagePath,
			saveFormat == "vhd" ? "fixed VHD" : saveFormat == "vhdx" ? "dynamic VHDX" : "raw image");
		return s.join('\n');
	}
	if (unattendFlags)
		s << QStringLiteral("Windows User Experience options: 0x%1").arg(unattendFlags, 0, 16);
	if (validateMd5)
		s << QStringLiteral("Runtime UEFI media validation: Yes");
	if (persistenceSize)
		s << QStringLiteral("Persistent partition: %1").arg(formatSize(persistenceSize));
	if (checkBadBlocks)
		s << QStringLiteral("Bad blocks check: %1%2").arg(badBlocksPassesName(badBlocksType),
			detectFakes ? ", with fake drive detection" : "");
	if (verifyWrite)
		s << QStringLiteral("Verify after writing: Yes");
	if (mode != Mode::DDImage) {
		s << QStringLiteral("Partition scheme: %1").arg(ps[partitionScheme]);
		s << QStringLiteral("Target system: %1").arg(dualBiosUefi ? "BIOS or UEFI" : (targetSystem == TT_UEFI ? "UEFI (non CSM)" : "BIOS (or UEFI-CSM)"));
		s << QStringLiteral("File system: %1, cluster size: %2").arg(fsName(fs),
			clusterSize ? clusterLabel(clusterSize) : QStringLiteral("default"));
		s << QStringLiteral("Volume label: '%1'").arg(label);
		s << QStringLiteral("Quick format: %1").arg(quickFormat ? "Yes" : "No");
		if (extendedLabel)
			s << QStringLiteral("Extended label and icon files: Yes");
		if (extraPartitions & XP_UEFI_NTFS)
			s << QStringLiteral("Extra partition: UEFI:NTFS");
		if (bootType != BT_NON_BOOTABLE && targetSystem == TT_BIOS) {
			if (!ldlinuxSys.isEmpty())
				s << QStringLiteral("Syslinux files: %1, %2").arg(ldlinuxSys, ldlinuxBss);
			if (!grub2Core.isEmpty())
				s << QStringLiteral("GRUB core.img: %1").arg(grub2Core);
			if (bootType == BT_FREEDOS)
				s << QStringLiteral("DOS keyboard: %1, codepage %2").arg(dosKeyboard).arg(dosCodepage);
			if (allowDualUefiBios)
				s << QStringLiteral("Dual UEFI/BIOS mode for Windows images: Yes");
			if (!useCustomMbr)
				s << QStringLiteral("Custom isoLX MBR: disabled");
		}
	}
	return s.join('\n');
}

}  // namespace isolx
