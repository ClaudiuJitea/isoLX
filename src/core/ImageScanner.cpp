/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2025 Pete Batard (Rufus iso.c: check_iso_props, ExtractISO scan)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "core/ImageScanner.h"
#include "core/IsoReader.h"
#include "core/VirtualDisk.h"
#include "core/WimInfo.h"
#include "core/ConfigPatch.h"
#include "core/Log.h"
#include "core/Util.h"

#include <QFile>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>

namespace isolx {

namespace {

// Names from iso.c
const char* const kSyslinuxCfg[] = { "isolinux.cfg", "syslinux.cfg", "extlinux.conf", "txt.cfg", "live.cfg" };
const char* const kIsolinuxBin[] = { "isolinux.bin", "boot.bin" };
const char* const kGrubDirname[] = { "/boot/grub/i386-pc", "/boot/grub2/i386-pc" };
const char* const kWininstName[] = { "install.wim", "install.esd", "install.swm" };
const char* const kPeDirname[] = { "/i386", "/amd64", "/minint" };
const char* const kPeFile[] = { "ntdetect.com", "setupldr.bin", "txtsetup.sif" };
const char* const kReactosName[] = { "setupldr.sys", "freeldr.sys" };
const char* const kMd5sumName[] = { "md5sum.txt", "MD5SUMS" };
const char* const kEfiBootname[] = { "boot", "grub", "mm" };
const char* const kEfiArchname[] = { "", "ia32", "x64", "arm", "aa64", "ia64", "riscv64", "loongarch64", "ebc" };

bool ieq(const QString& a, const char* b)
{
	return a.compare(QLatin1String(b), Qt::CaseInsensitive) == 0;
}

}  // namespace

// Port of GetSyslinuxVersion() (syslinux.c), with the "extra version" (e.g. "/pre1")
uint16_t syslinuxVersion(const QByteArray& buf, QString* str, QString* ext)
{
	static const QByteArray kLinux("LINUX ");
	static const char kUnauthorized[] = { '<', '>', ':', '|', '*', '?', '\\', '/' };
	if (ext)
		ext->clear();
	if (buf.size() < 256)
		return 0;
	for (int i = 64; i < buf.size() - 64; i++) {
		i = buf.indexOf(kLinux, i);
		if (i < 3 || i >= buf.size() - 64)
			break;
		const QByteArray prefix = buf.mid(i - 3, 3);
		if (prefix != "ISO" && prefix != "SYS")
			continue;
		int p = i + kLinux.size();
		auto readNum = [&](int* pos) {
			long v = 0;
			int start = *pos;
			while (*pos < buf.size() && buf[*pos] >= '0' && buf[*pos] <= '9' && *pos - start < 4)
				v = v * 10 + (buf[(*pos)++] - '0');
			return *pos == start ? -1L : v;
		};
		const int verStart = p;
		long major = readNum(&p);
		if (major < 0 || major > 255 || p >= buf.size())
			continue;
		p++;  // the '.'
		long minor = readNum(&p);
		if (minor < 0 || minor > 255)
			continue;
		const uint16_t version = (uint16_t)((major << 8) | minor);
		if (version == 0)
			continue;
		if (str)
			*str = QStringLiteral("%1.%2").arg(major).arg(minor, 2, 10, QChar('0'));
		if (ext) {
			// The rest of the version string up to NUL, e.g. "-pre1 2018-02-03" (syslinux.c)
			int end = p;
			while (end < buf.size() && buf[end] != 0 && end - p < 64)
				end++;
			QByteArray e = buf.mid(p, end - p);
			// Ensure that our extra version string starts with a slash
			if (!e.isEmpty())
				e[0] = '/';
			else
				e = "/";
			// Remove the "x.yz-" duplicate if present (e.g. "6.04-pre1 6.04-pre1")
			int j = 0;
			while (verStart + j < buf.size() && j + 1 < e.size() && buf[verStart + j] == e[1 + j] && buf[verStart + j] != ' ')
				j++;
			if (j + 1 < e.size() && e[j + 1] == '-')
				j++;
			if (j >= 4) {
				e[j] = '/';
				e = e.mid(j);
			}
			while (e.size() > 1 && (e.endsWith(' ') || e.endsWith('*')))
				e.chop(1);
			for (int k = 1; k < e.size(); k++)
				for (char u : kUnauthorized)
					if (e[k] == u)
						e[k] = '_';
			*ext = e.size() <= 1 ? QString() : QString::fromLatin1(e);
		}
		return version;
	}
	return 0;
}

// Port of sanitize_label() (parser.c)
QString sanitizeLabel(const QString& in)
{
	static const char* const kRemove[] = { "-i386", "-i686", "-amd64", "-x86-64", ".x86-64",
		"-x64", "-armhf", "-arm64", "-aarch64", "-32-bit", "-64-bit", "-32bit", "-64bit",
		"-intel", "-cd", "-dvd", "-standard", "-live", "-install", "-server", "-net",
		"-desktop", "-lts", "-studio", "-baseos", "-kde", "-xfce", "-lxde", "-gnome",
		"-mate", "-unstable", "-debug", "-release", "-final", "-stream", "-cinnamon",
		"-cinn", "-leap", "-tumbleweed", "-budgie", "-ws", "-iot", "-ostree", ".iso" };
	QByteArray l = in.toLatin1();
	for (char& c : l) {
		if (c >= 'A' && c <= 'Z')
			c += 0x20;
		if ((c < '0' && c != '.') || (c > '9' && c < 'a') || (c > 'z'))
			c = '-';
	}
	while (l.startsWith('-'))
		l.remove(0, 1);
	if (l.size() <= 1)
		return QString::fromLatin1(l);
	while (l.size() > 1 && l.endsWith('-'))
		l.chop(1);
	if (l.size() <= 1)
		return QString::fromLatin1(l);
	while (l.contains("--"))
		l.replace("--", "-");
	for (const char* r : kRemove) {
		int i = l.indexOf(r);
		if (i >= 0)
			l.remove(i, (int)strlen(r));
	}
	return QString::fromLatin1(l);
}

// Port of GetGrubVersion() (iso.c). The version string in normal.mod follows the
// "GRUB  version %s" format string. Returns the version with Rufus's suffixes
// ("-nonstandard", "-gdie", "-<label>" for 2.06), which name the folders on the
// download server.
QString grubVersion(const QByteArray& buf, uint8_t hasGrub2, const QString& isoLabel, QString* rawVersion)
{
	static const char* const kVersionStr[] = { "GRUB  version %s", "GRUB version %s" };
	static const QByteArray kGdie("grub_debug_is_enabled");
	QByteArray version;
	for (const char* vs : kVersionStr) {
		const QByteArray pat(vs);
		for (int i = buf.indexOf(pat); i >= 0; i = buf.indexOf(pat, i + 1)) {
			int start = i + pat.size() + 1;
			// For CentOS, who decided to add a '\n' after "GRUB  version %s"
			if (start < buf.size() && buf[start] == 0)
				start++;
			int end = start;
			while (end < buf.size() && buf[end] != 0 && end - start < 190)
				end++;
			version = buf.mid(start, end - start);
		}
	}
	const bool gdie = buf.contains(kGdie);
	QString v = QString::fromLatin1(version);
	if (rawVersion)
		*rawVersion = v;
	if (v.startsWith('0'))  // Kaspersky obfuscation, see Rufus issue #467
		v.clear();
	if (v.isEmpty())
		return v;
	const bool appendLabel = v == "2.06";
	if ((hasGrub2 & 0x7f) > 1)
		v += "-nonstandard";
	if (gdie)
		v += "-gdie";
	if (appendLabel)
		v += "-" + isoLabel;
	return sanitizeLabel(v);
}

// Port of GetGrubFs(): file systems that a GRUB EFI binary can read ("fshelp" dependants)
QStringList grubFilesystems(const QByteArray& buf)
{
	static const QByteArray kFshelp("fshelp", 7);  // includes the NUL
	QStringList fses;
	for (int i = buf.indexOf(kFshelp); i >= 0; i = buf.indexOf(kFshelp, i + 1)) {
		int start = i + kFshelp.size();
		int end = start;
		while (end < buf.size() && buf[end] != 0 && end - start < 12)
			end++;
		if (end > start && end - start < 12 && end < buf.size() && buf[end] == 0) {
			const QString f = QString::fromLatin1(buf.mid(start, end - start));
			if (!fses.contains(f))
				fses << f;
		}
	}
	return fses;
}

namespace {

bool readSmallFile(IsoReader& iso, const QString& wanted, QByteArray* out, uint64_t maxSize = 4 * MB)
{
	bool found = false;
	iso.walk([&](const IsoReader::Entry& e, const std::function<bool(const IsoReader::Sink&)>& read) {
		if (e.isDir) {
			// Only descend into directories on the path to the wanted file
			if (!wanted.startsWith(e.path() + "/", Qt::CaseInsensitive))
				iso.skipChildren();
			return true;
		}
		if (e.path().compare(wanted, Qt::CaseInsensitive) != 0)
			return true;
		if (e.size <= maxSize) {
			read([&](const uint8_t* d, size_t l) {
				out->append(reinterpret_cast<const char*>(d), (int)l);
				return true;
			});
			found = true;
		}
		return false;  // stop
	});
	return found;
}

void scanRawHeader(QFile& f, ImageReport* r)
{
	QByteArray hdr = f.read(1024);
	if (hdr.size() >= 512 && (uint8_t)hdr[510] == 0x55 && (uint8_t)hdr[511] == 0xAA) {
		// Ignore all-zero partition tables with just a signature (some ISOs)
		bool hasPart = false;
		for (int i = 0; i < 4; i++)
			if (hdr[0x1BE + i * 16 + 4] != 0)
				hasPart = true;
		r->isBootableImg = hasPart ? 1 : 0;
	}
	if (hdr.size() >= 520 && hdr.mid(512, 8) == "EFI PART")
		r->isBootableImg = 1;
}

// Bytes missing at the end of an ISO, going by the size in its primary volume descriptor
// (Rufus: mismatch_size). 0 when the size is right, or not declared.
uint64_t missingIsoBytes(QFile& f)
{
	if (!f.seek(16 * 2048))
		return 0;
	const QByteArray pvd = f.read(2048);
	if (pvd.size() < 132 || !pvd.startsWith(QByteArray("\x01" "CD001", 6)))
		return 0;
	auto u = [&pvd](int i) { return (uint64_t)(uint8_t)pvd[i]; };
	const uint64_t blocks = u(80) | u(81) << 8 | u(82) << 16 | u(83) << 24;
	const uint64_t declared = blocks * (u(128) | u(129) << 8);
	const uint64_t actual = (uint64_t)f.size();
	return declared > actual ? declared - actual : 0;
}

// The first bytes of a compressed image. Empty, with *error, when it can't be decompressed.
QByteArray peekCompressed(const QStringList& cmd, const std::atomic_bool* cancel, QString* error)
{
	constexpr qint64 kWanted = 1024;
	QProcess p;
	p.start(cmd.first(), cmd.mid(1));
	QByteArray head;
	QElapsedTimer t;
	t.start();
	if (p.waitForStarted(10000)) {
		while (head.size() < kWanted && t.elapsed() < 20000 && !(cancel && cancel->load())) {
			p.waitForReadyRead(200);
			head += p.read(kWanted - head.size());
			if (p.state() == QProcess::NotRunning && p.bytesAvailable() == 0)
				break;
		}
	}
	if (head.isEmpty()) {
		*error = QString::fromUtf8(p.readAllStandardError()).trimmed();
		if (error->isEmpty())
			*error = p.error() == QProcess::UnknownError ? QStringLiteral("no data") : p.errorString();
	}
	p.kill();  // it only had to produce the first block
	p.waitForFinished(5000);
	return head;
}

}  // namespace

QString detectCompression(const QByteArray& h)
{
	auto u = [&](int i) { return (uint8_t)h[i]; };
	if (h.size() >= 2 && u(0) == 0x1F && u(1) == 0x8B)
		return "gz";
	if (h.size() >= 6 && h.startsWith(QByteArray("\xFD" "7zXZ\x00", 6)))
		return "xz";
	if (h.size() >= 4 && u(0) == 0x28 && u(1) == 0xB5 && u(2) == 0x2F && u(3) == 0xFD)
		return "zst";
	if (h.size() >= 3 && h.startsWith("BZh"))
		return "bz2";
	if (h.size() >= 4 && h.startsWith(QByteArray("PK\x03\x04", 4)))
		return "zip";
	if (h.size() >= 6 && h.startsWith(QByteArray("\x5D\x00\x00", 3)))
		return "lzma";
	return QString();
}

QStringList decompressorCommand(const QString& c, const QString& path)
{
	QString tool;
	QStringList args;
	if (c == "gz") { tool = "gzip"; args = { "-dc" }; }
	else if (c == "xz" || c == "lzma") { tool = "xz"; args = { "-dc" }; }
	else if (c == "zst") { tool = "zstd"; args = { "-dc", "-q" }; }
	else if (c == "bz2") { tool = "bzip2"; args = { "-dc" }; }
	else if (c == "zip") { tool = "unzip"; args = { "-p" }; }
	else
		return {};
	QString exe = findTool(tool);
	if (exe.isEmpty())
		return {};
	return QStringList{ exe } + args + QStringList{ path };
}

bool scanImage(const QString& path, ImageReport* report, QString* error, const std::atomic_bool* cancel)
{
	ImageReport r;
	r.path = path;
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly)) {
		*error = QStringLiteral("Could not open '%1': %2").arg(path, f.errorString());
		return false;
	}
	r.imageSize = (uint64_t)f.size();
	logInfo(QStringLiteral("Scanning image..."));

	QByteArray head = f.read(64);
	r.compression = detectCompression(head);
	if (!r.compression.isEmpty()) {
		r.isCompressed = true;
		const QStringList cmd = decompressorCommand(r.compression, path);
		if (cmd.isEmpty()) {
			*error = QStringLiteral("This image is compressed with '%1' but no decompressor was found. "
				"Install the matching tool (gzip, xz, zstd, bzip2 or unzip).").arg(r.compression);
			return false;
		}
		// Rufus checks the first sector of the decompressed data too: a .tar.gz or a .zip of
		// documents is not a disk image. isoLX only warns, as some boards boot without an MBR.
		QString peekErr;
		const QByteArray first = peekCompressed(cmd, cancel, &peekErr);
		if (cancel && cancel->load()) {
			*error = QStringLiteral("Scan cancelled");
			return false;
		}
		if (first.isEmpty()) {
			*error = QStringLiteral("This image could not be decompressed, it may be damaged: %1").arg(peekErr);
			return false;
		}
		r.noBootMarker = !(first.size() >= 512 && (uint8_t)first[510] == 0x55 && (uint8_t)first[511] == 0xAA) &&
		                 first.mid(512, 8) != "EFI PART";
		if (r.noBootMarker)
			logInfo("  WARNING: The compressed data does not start like a disk image (no MBR or GPT)");
		// Compressed images are disk images (Rufus: compressed .img, .img.xz, ...).
		r.isBootableImg = 1;
		r.label = QFileInfo(path).completeBaseName();
		logInfo(QStringLiteral("  Image is a '%1' compressed disk image").arg(r.compression));
		*report = r;
		return true;
	}

	// VHD / VHDX (Rufus mounts them and reads the MBR of the mounted disk)
	{
		VirtualDiskReader vd;
		QString vdErr;
		if (vd.open(path, &vdErr)) {
			r.isVhd = true;
			r.projectedSize = vd.size();
			r.label = QFileInfo(path).completeBaseName();
			logInfo(QStringLiteral("  Image is a %1 virtual disk (%2)").arg(vd.typeName(), formatSize(vd.size())));
			QByteArray mbr(512, '\0');
			if (vd.size() >= 512 && vd.read(0, mbr.data(), 512, &vdErr))
				r.isBootableImg = ((uint8_t)mbr[510] == 0x55 && (uint8_t)mbr[511] == 0xAA) ? 1 : 0;
			if (r.isBootableImg <= 0)
				logInfo("  The virtual disk has no MBR boot marker");
			*report = r;
			return true;
		}
		if (!vdErr.isEmpty()) {
			*error = vdErr;
			return false;
		}
	}

	f.seek(0);
	scanRawHeader(f, &r);
	const uint64_t missing = missingIsoBytes(f);
	f.close();

	IsoReader iso;
	if (iso.open(path)) {
		r.isIso = true;
		r.missingBytes = missing;
		if (missing)
			logInfo(QStringLiteral("  WARNING: This ISO is truncated: %1 of data is missing").arg(formatSize(missing)));
		r.isUdf = iso.isUdf();
		r.label = iso.label();
		r.rh8Derivative = isRedHat8Derivative(r.label);
		logInfo(QStringLiteral("  Image is an %1 image").arg(r.isUdf ? "UDF" : "ISO9660"));
		QStringList configPaths, isolinuxPaths;
		uint64_t totalBlocks = 0;
		int fileCount = 0;

		bool ok = iso.walk([&](const IsoReader::Entry& e, const std::function<bool(const IsoReader::Sink&)>&) {
			if (cancel && cancel->load())
				return false;
			if (e.deepDirectory) {
				r.hasDeepDirectories = true;
				return true;
			}
			if (e.isSymlink)
				r.hasSymlinks = r.isUdf ? SYMLINKS_UDF : SYMLINKS_RR;
			if (e.name.size() > 64)
				r.hasLongFilename = true;
			const QString& dir = e.dir;
			const QString& base = e.name;
			const QString full = e.path();

			if (e.isDir) {
				for (size_t i = 0; i < std::size(kGrubDirname); i++)
					if (ieq(full, kGrubDirname[i]))
						r.hasGrub2 = (uint8_t)(i + 1);
				return true;
			}
			fileCount++;

			for (size_t i = 0; i < std::size(kSyslinuxCfg); i++) {
				if (ieq(base, kSyslinuxCfg[i])) {
					if (i < 3)
						configPaths << full;
					if (i == 1 && ieq(dir, "/efi/boot"))
						r.hasEfiSyslinux = true;
				}
			}
			for (size_t i = 0; i < std::size(kGrubDirname); i++)
				if (ieq(dir, kGrubDirname[i]))
					r.hasGrub2 = (uint8_t)(i + 1);
			if (ieq(base, "ldlinux.c32"))
				r.hasLdlinuxC32 = true;
			if (dir.startsWith("/casper", Qt::CaseInsensitive)) {
				r.usesCasper = true;
				if (dir.contains("pop-os"))
					r.disableIso = true;
			}
			if (ieq(dir, "/proxmox"))
				r.disableIso = true;
			if (e.isSymlink && e.size == 0 && base == "live" && e.symlinkTarget == "casper")
				r.needsNtfs = true;

			if (dir.isEmpty()) {
				if (ieq(base, "bootmgr"))
					r.hasBootmgr = true;
				if (ieq(base, "bootmgr.efi")) {
					r.efiBootEntries.append({ EBT_BOOTMGR, full });
					r.hasEfi |= 1;
					r.hasBootmgrEfi = true;
				}
				if (ieq(base, "grldr"))
					r.hasGrub4dos = true;
				if (ieq(base, "kolibri.img"))
					r.hasKolibrios = true;
				if (ieq(base, ".miso"))
					r.disableIso = true;
				if (ieq(base, "autorun.inf"))
					r.hasAutorun = true;
				for (size_t i = 0; i < std::size(kMd5sumName); i++)
					if (ieq(base, kMd5sumName[i]))
						r.hasMd5sum = (uint8_t)(i + 1);
			}
			if (r.reactosPath.isEmpty())
				for (const char* n : kReactosName)
					if (ieq(base, n))
						r.reactosPath = full;
			if (r.efiImgPath.isEmpty() && base.size() >= 7 && base.startsWith("efi", Qt::CaseInsensitive) &&
			    base.endsWith(".img", Qt::CaseInsensitive))
				r.efiImgPath = full;
			if (dir.startsWith("/efi/", Qt::CaseInsensitive)) {
				for (size_t k = 0; k < std::size(kEfiBootname); k++) {
					for (size_t i = 0; i < std::size(kEfiArchname); i++) {
						if (ieq(base, QStringLiteral("%1%2.efi").arg(kEfiBootname[k], kEfiArchname[i]).toLatin1().constData())) {
							if (k == 0)
								r.hasEfi |= (uint16_t)(2 << i);
							r.efiBootEntries.append({ (uint8_t)k, full });
						}
					}
				}
			}
			if (dir.endsWith("/sources", Qt::CaseInsensitive)) {
				for (size_t i = 0; i < std::size(kWininstName); i++) {
					if (ieq(base, kWininstName[i])) {
						r.wininstPaths << full;
						if (e.size >= 4 * GB)
							r.has4GBFile |= (uint8_t)(0x10 << i);
					}
				}
			}
			if (ieq(dir, "/sources/$OEM$/$$/Panther") && ieq(base, "unattend.xml"))
				r.hasPantherUnattend = true;
			for (size_t i = 0; i < std::size(kPeDirname); i++)
				if (ieq(dir, kPeDirname[i]))
					for (size_t j = 0; j < std::size(kPeFile); j++)
						if (ieq(base, kPeFile[j]))
							r.winpe |= (uint16_t)((1 << j) << (std::size(kPeDirname) * i));
			for (const char* n : kIsolinuxBin)
				if (ieq(base, n))
					isolinuxPaths << full;
			if (e.size >= 4 * GB && (r.has4GBFile & 0x0f) != 0x0f)
				r.has4GBFile++;
			if (e.size)
				totalBlocks += (e.size + 2047) / 2048;
			return true;
		});
		if (cancel && cancel->load()) {
			*error = QStringLiteral("Scan cancelled");
			return false;
		}
		if (!ok && fileCount == 0) {
			*error = iso.lastError();
			return false;
		}
		r.projectedSize = totalBlocks * 2048;

		// Windows version and editions (PopulateWindowsVersion), boot.wim UI language (GetUILanguage)
		auto wimIndex = [&iso](const QString& path, QList<WimImage>* images) {
			QByteArray xml;
			QString e;
			const bool ok = readWimXml([&](uint64_t off, size_t len, QByteArray* out) {
				return iso.readRange(path, off, len, out);
			}, &xml, &e) && parseWimXml(xml, images);
			if (!ok)
				logInfo(QStringLiteral("  Could not read the WIM index of %1%2").arg(path, e.isEmpty() ? QString() : ": " + e));
			return ok;
		};
		if (r.hasWininst()) {
			QList<WimImage> images;
			if (wimIndex(r.wininstPaths.first(), &images)) {
				r.wimImages = images;
				r.winVersion = windowsVersion(images.first());
			}
		}
		r.bootWimLanguage = QStringLiteral("en-US");
		if (r.hasWininst() && iso.fileSize("sources/boot.wim") > 0) {
			QList<WimImage> images;
			if (wimIndex("sources/boot.wim", &images) && images.size() > 1 && !images[1].languages.isEmpty())
				r.bootWimLanguage = images[1].languages.first();
		}

		// Syslinux config and version (post-scan part of ExtractISO)
		if (!configPaths.isEmpty()) {
			QString best;
			for (const QString& c : configPaths) {
				if (c.compare("/boot/i386/loader/isolinux.cfg", Qt::CaseInsensitive) == 0 ||
				    c.compare("/boot/x86_64/loader/isolinux.cfg", Qt::CaseInsensitive) == 0) {
					best = c;
					break;
				}
				if (best.isEmpty() || best.size() >= c.size())
					best = c;
			}
			r.cfgPath = best;
			logInfo(QStringLiteral("  Will use '%1' for Syslinux").arg(best));
			// Version from isolinux.bin. If several differ, prefer the one next to the config file.
			const QString cfgDir = best.section('/', 0, -2);
			for (const QString& p : isolinuxPaths) {
				QByteArray buf;
				if (!readSmallFile(iso, p, &buf))
					continue;
				QString vs, ext;
				const uint16_t v = syslinuxVersion(buf, &vs, &ext);
				if (!v)
					continue;
				if (r.slVersion == 0) {
					r.slVersion = v;
					r.slVersionStr = vs;
					r.slVersionExt = ext;
				} else if (r.slVersion != v || r.slVersionExt != ext) {
					logInfo(QStringLiteral("  Found conflicting isolinux versions: %1%2 and '%3' (%4%5)")
						.arg(r.slVersionStr, r.slVersionExt, p, vs, ext));
					if (p.startsWith(cfgDir + "/", Qt::CaseInsensitive)) {
						r.slVersion = v;
						r.slVersionStr = vs;
						r.slVersionExt = ext;
					}
				}
			}
			if (r.slVersion == 0) {
				// Rufus forces the embedded versions (4.07 or 6.04) when detection fails
				r.slVersion = r.hasLdlinuxC32 ? 0x0604 : 0x0407;
				r.slVersionStr = r.hasLdlinuxC32 ? "6.04" : "4.07";
				logInfo(QStringLiteral("  Warning: Could not detect Isolinux version - Forcing to %1 (embedded)").arg(r.slVersionStr));
			} else {
				logInfo(QStringLiteral("  Detected Syslinux version: %1%2").arg(r.slVersionStr, r.slVersionExt));
				if ((r.slVersion >> 8) < 5 && r.hasLdlinuxC32)
					logInfo("  Warning: Conflict between Isolinux version and the presence of ldlinux.c32...");
			}
		}
		if (r.hasGrub2) {
			// normal.mod from the BIOS GRUB modules gives the version of the core.img we need
			QByteArray buf;
			const QString mod = QStringLiteral("%1/normal.mod").arg(kGrubDirname[r.hasGrub2 - 1]);
			if (readSmallFile(iso, mod, &buf)) {
				QString raw;
				r.grub2Version = grubVersion(buf, r.hasGrub2, r.label, &raw);
				logInfo(QStringLiteral("  Detected GRUB version: %1 (from '%2')").arg(raw, mod));
			} else {
				logInfo(QStringLiteral("  Could not read Grub version from '%1'").arg(mod));
			}
			if (r.grub2Version.isEmpty()) {
				logInfo("  Could not detect Grub version");
				r.hasGrub2 &= 0x80;
			}
		}
		// GRUB EFI binaries: version (if still unknown) and the file systems they can read
		QStringList grubFses;
		for (const EfiBootEntry& e : r.efiBootEntries) {
			if (e.type != EBT_GRUB)
				continue;
			QByteArray buf;
			if (!readSmallFile(iso, e.path, &buf, 16 * MB)) {
				logInfo(QStringLiteral("  Could not read Grub version from '%1'").arg(e.path));
				continue;
			}
			r.hasGrub2 |= 0x80;
			QString raw;
			const QString v = grubVersion(buf, r.hasGrub2, r.label, &raw);
			logInfo(QStringLiteral("  Detected GRUB version: %1 (from '%2')").arg(raw, e.path));
			if (r.grub2Version.isEmpty())
				r.grub2Version = v;
			for (const QString& f : grubFilesystems(buf))
				if (!grubFses.contains(f))
					grubFses << f;
		}
		static const char* const kGrubFsName[] = { "fat", "exfat", "ntfs" };
		for (const QString& f : grubFses)
			for (size_t j = 0; j < std::size(kGrubFsName); j++)
				if (f.compare(QLatin1String(kGrubFsName[j]), Qt::CaseInsensitive) == 0)
					r.hasGrub2Fs |= (uint8_t)(1 << j);
		if (!grubFses.isEmpty())
			logInfo(QStringLiteral("  Supported GRUB filesystems: %1").arg(grubFses.join(", ")));
		if (r.hasWinPE()) {
			// WinPE 1.x: /minint in txtsetup.sif's OsLoadOptions decides the MBR disk ID (0x80/0x81)
			const char* base = ((r.winpe & WINPE_I386) == WINPE_I386) ? "i386"
				: (((r.winpe & WINPE_AMD64) == WINPE_AMD64) ? "amd64" : "minint");
			QByteArray buf;
			if (readSmallFile(iso, QStringLiteral("/%1/txtsetup.sif").arg(base), &buf)) {
				for (const QByteArray& line : buf.split('\n')) {
					const QByteArray t = line.trimmed();
					if (t.toLower().startsWith("osloadoptions")) {
						r.usesMinint = t.toLower().contains("/minint");
						logInfo(QStringLiteral("  Checking txtsetup.sif: %1").arg(QString::fromLatin1(t)));
						break;
					}
				}
			}
		}
		if (!r.isEfiBootable() && r.hasEfiImg()) {
			// Rufus checks for EFI bootloaders inside efi.img (HasEfiImgBootLoaders). Assume yes.
			r.hasEfi = 0x8000;
		}
		r.isWindowsImg = false;
	} else if (r.isBootableImg <= 0 && !r.isVhd) {
		*error = QStringLiteral("This image is either non-bootable, or it uses a boot or compression method "
			"that isoLX does not support...");
		return false;
	}

	if (r.isIso && r.isBootableImg > 0)
		logInfo("  Image is an ISOHybrid: it can be written in ISO mode or DD mode");
	logInfo(r.summary());
	*report = r;
	return true;
}

}  // namespace isolx
