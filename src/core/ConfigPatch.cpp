/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2025 Pete Batard (Rufus iso.c, parser.c)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "ConfigPatch.h"

#include <QRegularExpression>
#include <QStringDecoder>

namespace isolx {

namespace {

const char* const kSyslinuxCfg[] = { "isolinux.cfg", "syslinux.cfg", "extlinux.conf", "txt.cfg", "live.cfg" };
const char* const kGrubCfg[] = { "grub.cfg", "loopback.cfg" };
constexpr int kMaxOccurrences = 4;

QString escapeSpaces(const QString& s)
{
	return QString(s).replace(' ', QStringLiteral("\\x20"));
}

}  // namespace

ConfigProps configProps(const QString& dir, const QString& name)
{
	ConfigProps p;
	for (const char* n : kSyslinuxCfg) {
		if (name.compare(QLatin1String(n), Qt::CaseInsensitive) == 0) {
			p.isCfg = true;  // Required for "extlinux.conf"
			p.isSyslinuxCfg = true;
		}
	}
	if (dir.compare("/loader/entries", Qt::CaseInsensitive) == 0)
		p.isConf = name.size() > 4 && name.endsWith(".conf", Qt::CaseInsensitive);
	if (name.size() >= 4 && name.endsWith(".cfg", Qt::CaseInsensitive)) {
		p.isCfg = true;
		for (const char* n : kGrubCfg)
			if (name.compare(QLatin1String(n), Qt::CaseInsensitive) == 0)
				p.isGrubCfg = true;
		if (name.compare("menu.cfg", Qt::CaseInsensitive) == 0)
			p.isMenuCfg = true;
	}
	return p;
}

bool replaceInTokenData(QByteArray* data, const QString& token, const QString& src, const QString& rep)
{
	if (token.isEmpty() || src.isEmpty() || src == rep || data->isEmpty())
		return false;
	// Keep the encoding of the file: UTF-16LE with a BOM, otherwise UTF-8/ANSI (bytes we
	// don't touch are kept as they are, as Rufus does through its "ANSI" mode)
	const bool utf16 = data->startsWith("\xFF\xFE");
	QString text;
	if (utf16)
		text = QStringDecoder(QStringDecoder::Utf16LE)(data->mid(2));
	else
		text = QString::fromLatin1(*data);  // byte-preserving
	const QString s = utf16 ? src : QString::fromLatin1(src.toUtf8());
	const QString r = utf16 ? rep : QString::fromLatin1(rep.toUtf8());
	const QString t = utf16 ? token : QString::fromLatin1(token.toUtf8());

	bool replaced = false;
	QStringList lines = text.split('\n');
	for (QString& line : lines) {
		int i = 0;
		while (i < line.size() && (line[i] == ' ' || line[i] == '\t'))
			i++;
		// Our token should begin a line, followed by at least one blank
		if (line.mid(i, t.size()).compare(t, Qt::CaseInsensitive) != 0)
			continue;
		i += (int)t.size();
		const int ns = i;
		while (i < line.size() && (line[i] == ' ' || line[i] == '\t'))
			i++;
		if (i == ns)
			continue;
		int n = 0;
		while (n < kMaxOccurrences) {
			const int pos = (int)line.indexOf(s, i);
			if (pos < 0)
				break;
			line.replace(pos, s.size(), r);
			i = pos + (int)r.size();
			n++;
		}
		if (n > 0)
			replaced = true;
	}
	if (!replaced)
		return false;
	text = lines.join('\n');
	text.remove('\r');  // dos2unix
	if (utf16) {
		QByteArray out("\xFF\xFE");
		out.append(reinterpret_cast<const char*>(text.utf16()), text.size() * 2);
		*data = out;
	} else {
		*data = text.toLatin1();
	}
	return true;
}

bool fixConfig(QByteArray* data, const ConfigProps& props, const ConfigFixContext& ctx, QStringList* log)
{
	bool modified = false;

	// Add persistence to the kernel options
	if (ctx.persistence && (props.isGrubCfg || props.isMenuCfg || props.isSyslinuxCfg)) {
		const QString append = props.isGrubCfg ? QStringLiteral("linux") : QStringLiteral("append");
		if (replaceInTokenData(data, append, "file=/cdrom/preseed", "persistent file=/cdrom/preseed")) {
			// Ubuntu & derivatives are assumed to use 'file=/cdrom/preseed/...' somewhere in
			// their kernel options and use 'persistent' as keyword.
			log->append("  Added 'persistent' kernel option");
			modified = true;
			// Also remove Ubuntu's "maybe-ubiquity" to avoid splash screen (GRUB only)
			if (props.isGrubCfg && replaceInTokenData(data, "linux", "maybe-ubiquity", ""))
				log->append("  Removed 'maybe-ubiquity' kernel option");
		} else if (replaceInTokenData(data, append, "boot=casper", "boot=casper persistent")) {
			// Linux Mint uses "boot=casper", and also "linux /casper/vmlinuz": this must come first
			log->append("  Added 'persistent' kernel option");
			modified = true;
		} else if (replaceInTokenData(data, "linux", "/casper/vmlinuz", "/casper/vmlinuz persistent")) {
			// Ubuntu 23.04 and later (GRUB only)
			log->append("  Added 'persistent' kernel option");
			modified = true;
		} else if (replaceInTokenData(data, "kernel", "/casper/vmlinuz", "/casper/vmlinuz persistent")) {
			// Some people might use "kernel" in their Syslinux config instead of "linux"
			log->append("  Added 'persistent' kernel option");
			modified = true;
		} else if (replaceInTokenData(data, append, "boot=live", "boot=live persistence")) {
			// Debian & derivatives use 'boot=live' and 'persistence' as keyword
			log->append("  Added 'persistence' kernel option");
			modified = true;
		}
	}

	// Config files that need the ISO label for the kernel command line, which may differ
	// from the USB label. Spaces in these labels are written as \x20.
	if ((props.isCfg || props.isConf) && !ctx.isoLabel.isEmpty() && !ctx.usbLabel.isEmpty()) {
		// "linuxefi" for older GRUB EFI, "$linux" for openSUSE, "search" for Arch, "for" for
		// Artix, and the isolinux/syslinux tokens, so that all config files are treated alike
		static const char* const tokens[] = { "options", "append", "linux", "linuxefi", "$linux", "search", "for" };
		const QString iso = escapeSpaces(ctx.isoLabel), usb = escapeSpaces(ctx.usbLabel);
		bool patched = false;
		for (const char* t : tokens)
			if (replaceInTokenData(data, QLatin1String(t), iso, usb))
				patched = true;
		if (patched) {
			log->append(QStringLiteral("  Patched label: '%1' ➔ '%2'").arg(iso, usb));
			modified = true;
		}
		// Red Hat 8.2+ derivatives need 'inst.repo' instead of 'inst.stage2' (except netinst)
		if (ctx.rh8Derivative) {
			patched = false;
			for (const char* t : tokens)
				if (replaceInTokenData(data, QLatin1String(t), "inst.stage2", "inst.repo"))
					patched = true;
			if (patched) {
				log->append("  Patched: 'inst.stage2' ➔ 'inst.repo'");
				modified = true;
			}
		}
	}

	// FreeNAS
	if (props.isGrubCfg && !ctx.isoLabel.isEmpty() && !ctx.usbLabel.isEmpty()) {
		const QString iso = "cd9660:/dev/iso9660/" + ctx.isoLabel, usb = "msdosfs:/dev/msdosfs/" + ctx.usbLabel;
		if (replaceInTokenData(data, "set", iso, usb)) {
			log->append(QStringLiteral("  Patched: '%1' ➔ '%2'").arg(iso, usb));
			modified = true;
		}
	}
	return modified;
}

bool isRedHat8Derivative(const QString& label)
{
	static const QRegularExpression re(QStringLiteral(
		"^(AlmaLinux-[8-9]|Fedora.*-3[3-9]|CentOS.*-[8-9]|Circle.*-[8-9]|OL-[8-9]|RHEL-[8-9]|Rocky-[8-9]|MIRACLE-LINUX-[8-9])"));
	return re.match(label).hasMatch();
}

}  // namespace isolx
