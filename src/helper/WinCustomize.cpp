/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2022-2026 Pete Batard (Rufus wue.c, hash.c)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WinCustomize.h"
#include "BlockDevice.h"
#include "Protocol.h"

#include "core/Log.h"
#include "core/Unattend.h"
#include "core/Util.h"
#include "core/WimInfo.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>

#include <cerrno>
#include <cstring>
#include <sys/mount.h>
#include <unistd.h>

namespace isolx {

namespace {

const char* const kEfiArchname[] = { "", "ia32", "x64", "arm", "aa64", "ia64", "riscv64", "loongarch64", "ebc" };
constexpr int kArchMax = (int)(sizeof(kEfiArchname) / sizeof(kEfiArchname[0]));

std::function<void(int)> patchProgress(int from, int to, const QString& what)
{
	return [=](int pct) {
		proto::progress(proto::OP_PATCH, from + (to - from) * pct / 100, QStringLiteral("%1: %2%").arg(what).arg(pct));
	};
}

// "/abs/root/efi/boot/x" -> "/efi/boot/x"
QString relTo(const QString& root, const QString& path)
{
	return path.mid(root.size());
}

bool writeWhole(const QString& path, const QByteArray& data, QString* error)
{
	QFile f(path);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate) || f.write(data) != data.size() || !f.flush()) {
		*error = QStringLiteral("Could not write '%1': %2").arg(path, f.errorString());
		return false;
	}
	f.close();
	return true;
}

QByteArray readSmall(const QString& path, qint64 max)
{
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly) || f.size() > max)
		return {};
	return f.readAll();
}

// GetPeArch(): IMAGE_FILE_HEADER.Machine
uint16_t peMachine(const QByteArray& b)
{
	if (b.size() < 0x40 || b[0] != 'M' || b[1] != 'Z')
		return 0;
	const uint32_t off = (uint8_t)b[0x3C] | ((uint8_t)b[0x3D] << 8) | ((uint8_t)b[0x3E] << 16) | ((uint32_t)(uint8_t)b[0x3F] << 24);
	if (off > (uint32_t)b.size() - 6 || memcmp(b.constData() + off, "PE\0\0", 4) != 0)
		return 0;
	return (uint16_t)((uint8_t)b[off + 4] | ((uint8_t)b[off + 5] << 8));
}

QString dataPath(const QString& dataDir, const QString& rel)
{
	return dataDir.isEmpty() ? findDataFile(rel) : dataDir + "/" + rel;
}

// Number of images in a WIM file, 0 on error
int wimImageCount(const QString& path)
{
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly))
		return 0;
	QByteArray xml;
	QString e;
	QList<WimImage> images;
	const bool ok = readWimXml([&f](uint64_t off, size_t len, QByteArray* out) {
		if (!f.seek((qint64)off))
			return false;
		*out = f.read((qint64)len);
		return out->size() == (int)len;
	}, &xml, &e) && parseWimXml(xml, &images);
	return ok ? (int)images.size() : 0;
}

}  // namespace

// Run wimlib-imagex, logging its messages and turning its "(NN%)" progress into ours
bool runWimlib(const QStringList& args, const QByteArray& input, const std::function<void(int)>& onPct, QString* error,
               const QString& progressLines)
{
	const QString tool = wimlibImagex();
	if (tool.isEmpty()) {
		*error = "wimlib-imagex is not installed (package 'wimtools' or 'wimlib')";
		return false;
	}
	proto::log(QStringLiteral("Running: wimlib-imagex %1").arg(args.join(' ')));
	QProcess p;
	p.setProcessChannelMode(QProcess::MergedChannels);
	p.start(tool, args);
	if (!p.waitForStarted(10000)) {
		*error = QStringLiteral("Could not start wimlib-imagex: %1").arg(p.errorString());
		return false;
	}
	if (!input.isEmpty())
		p.write(input);
	p.closeWriteChannel();
	static const QRegularExpression pctRe(QStringLiteral("\\((\\d+)%\\)"));
	QByteArray pending;
	int lastPct = -1;
	auto flush = [&](bool all) {
		pending += p.readAll();
		for (;;) {
			int cut = -1;
			for (int i = 0; i < pending.size(); i++) {
				if (pending[i] == '\n' || pending[i] == '\r') {
					cut = i;
					break;
				}
			}
			if (cut < 0) {
				if (!all || pending.isEmpty())
					return;
				cut = pending.size();
			}
			const QString line = QString::fromUtf8(pending.left(cut)).trimmed();
			pending.remove(0, cut + 1);
			if (line.isEmpty())
				continue;
			const auto m = pctRe.match(line);
			if (m.hasMatch()) {
				const int pct = m.captured(1).toInt();
				if (pct != lastPct && (progressLines.isEmpty() || line.startsWith(progressLines))) {
					lastPct = pct;
					if (onPct)
						onPct(pct);
				}
			} else {
				proto::log("  " + line);
			}
		}
	};
	while (!p.waitForFinished(200)) {
		flush(false);
		if (proto::cancelled()) {
			p.kill();
			p.waitForFinished(5000);
			*error = "Cancelled";
			return false;
		}
	}
	flush(true);
	if (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0) {
		*error = QStringLiteral("wimlib-imagex %1 failed (exit code %2)").arg(args.value(0)).arg(p.exitCode());
		return false;
	}
	return true;
}

// 'rel' under 'root', matching existing components without regard to case: Windows media
// list "EFI/Boot/bootx64.efi" or "efi/boot/BOOTX64.EFI", and ntfs3/exFAT mounts may be
// case sensitive. Components that don't exist are kept as given.
QString ciPath(const QString& root, const QString& rel)
{
	QString cur = root;
	const QStringList comps = rel.split('/', Qt::SkipEmptyParts);
	for (const QString& c : comps) {
		QString next = cur + "/" + c;
		if (!QFileInfo::exists(next)) {
			const QStringList entries = QDir(cur).entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
			for (const QString& e : entries) {
				if (e.compare(c, Qt::CaseInsensitive) == 0) {
					next = cur + "/" + e;
					break;
				}
			}
		}
		cur = next;
	}
	return cur;
}

bool copyFileOver(const QString& src, const QString& dst, QString* error)
{
	QFile in(src), out(dst);
	if (!in.open(QIODevice::ReadOnly)) {
		*error = QStringLiteral("Could not read '%1': %2").arg(src, in.errorString());
		return false;
	}
	bool ok = out.open(QIODevice::WriteOnly | QIODevice::Truncate);
	QByteArray buf(1024 * 1024, Qt::Uninitialized);
	qint64 n = 0;
	while (ok && (n = in.read(buf.data(), buf.size())) > 0)
		ok = out.write(buf.constData(), n) == n;
	if (n < 0) {
		*error = QStringLiteral("Could not read '%1': %2").arg(src, in.errorString());
		return false;
	}
	if (!ok || !out.flush()) {
		*error = QStringLiteral("Could not write '%1': %2").arg(dst, out.errorString());
		return false;
	}
	return true;
}

QString wimlibImagex()
{
	return findTool("wimlib-imagex");
}

QByteArray md5File(const QString& path)
{
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly))
		return {};
	QCryptographicHash h(QCryptographicHash::Md5);
	if (!h.addData(&f))
		return {};
	return h.result().toHex();
}

bool splitWim(const QString& wim, const QString& swm, double partSizeMb, uint64_t totalBytes,
              const std::function<void(int)>& onPct, QString* error)
{
	proto::log(QStringLiteral("Splitting: %1 (%2)").arg(wim, formatSize(totalBytes)));
	proto::status(QStringLiteral("Splitting %1...").arg(QFileInfo(wim).fileName()));
	return runWimlib({ "split", wim, swm, QString::number(partSizeMb, 'g', 10) }, {}, onPct, error);
}

IsoMount::~IsoMount()
{
	if (m_mounted) {
		QString e;
		if (!runTool({ findTool("umount"), m_dir.path() }, &e))
			umount2(m_dir.path().toUtf8().constData(), MNT_DETACH);
	}
}

bool IsoMount::mount(const QString& iso, QString* error)
{
	if (!m_dir.isValid()) {
		*error = "Could not create a temporary directory";
		return false;
	}
	QString e;
	for (const char* type : { "udf", "iso9660" }) {  // Windows ISOs are UDF
		if (runTool({ findTool("mount"), "-o", "ro,loop,nosuid,nodev,noexec", "-t", type, iso, m_dir.path() }, &e)) {
			m_mounted = true;
			return true;
		}
	}
	*error = QStringLiteral("Could not mount the image: %1").arg(e);
	return false;
}

QString IsoMount::path(const QString& rel) const
{
	return ciPath(m_dir.path(), rel);
}

bool splitWimFromIso(const QString& iso, const QString& isoRelPath, const QString& swm, uint64_t size,
                     const std::function<void(int)>& onPct, QString* error)
{
	// wimlib needs the WIM as a file
	IsoMount mnt;
	return mnt.mount(iso, error) && splitWim(mnt.path(isoRelPath), swm, 4094, size, onPct, error);
}

bool verifySplitWim(const QString& swm, QString* error)
{
	proto::log(QStringLiteral("Verifying the parts of %1").arg(QFileInfo(swm).fileName()));
	QString pattern = swm;
	pattern.insert(pattern.size() - 4, '*');  // install.swm, install2.swm...
	auto onPct = [](int pct) { proto::progress(proto::OP_VERIFY, pct, "Verifying install.wim"); };
	if (runWimlib({ "verify", swm, "--ref=" + pattern }, {}, onPct, error, {}))
		return true;
	if (!proto::cancelled())
		*error = "Verification failed: the parts of install.wim are not what was written.\n\n" + *error;
	return false;
}

bool applyWindowsCustomization(const QString& root, const ImageReport& img, int flags,
                               const QByteArray& unattendXml, bool validateMd5, ModifiedFiles* modified,
                               QString* error, const QString& dataDir)
{
	proto::log("Applying Windows customization:");
	proto::progress(proto::OP_PATCH, 0, "Applying Windows customization");
	proto::status("Applying Windows customization...");
	auto mark = [&](const QString& abs) {
		if (validateMd5 || img.hasMd5sum)
			modified->add(relTo(root, abs));
	};

	if (flags & UNATTEND_WINPE_SETUP_MASK) {
		// Create a backup of sources/appraiserres.dll and an empty one in its place, to allow
		// in-place upgrades without TPM/SB (setup.exe would extract its own if it were missing)
		const QString src = ciPath(root, "sources/appraiserres.dll");
		const QString bak = src + ".bak";
		bool renamed = true;
		if (QFileInfo::exists(src)) {
			QFile::remove(bak);
			renamed = ::rename(src.toUtf8().constData(), bak.toUtf8().constData()) == 0;
			if (renamed)
				proto::log(QStringLiteral("Renamed '%1' → '%2'").arg(relTo(root, src), relTo(root, bak)));
			else
				proto::log(QStringLiteral("Could not rename '%1': %2").arg(relTo(root, src), strerror(errno)));
		}
		if (renamed) {
			QString e;
			if (writeWhole(src, {}, &e)) {
				proto::log(QStringLiteral("Created '%1' placeholder").arg(relTo(root, src)));
				mark(src);
			}
		}
		// The 'setup.exe' wrapper for Windows 11 24H2 in-place upgrades
		if (img.winVersion.build >= 26000) {
			const QString setupExe = ciPath(root, "setup.exe");
			const QString setupDll = QFileInfo(setupExe).path() + "/setup.dll";
			const QByteArray head = readSmall(setupExe, 64 * 1024 * 1024);
			const uint16_t arch = peMachine(head);
			if (head.isEmpty()) {
				// No setup.exe: nothing to wrap
			} else if (arch != 0x8664 && arch != 0xAA64) {
				proto::log(QStringLiteral("WARNING: Unsupported arch 0x%1 -- in-place upgrade wrapper will not be added").arg(arch, 0, 16));
			} else if (QFileInfo::exists(setupDll) || ::rename(setupExe.toUtf8().constData(), setupDll.toUtf8().constData()) != 0) {
				proto::log(QStringLiteral("Could not rename '%1' to 'setup.dll'").arg(relTo(root, setupExe)));
			} else {
				proto::log(QStringLiteral("Renamed '%1' → '%2'").arg(relTo(root, setupExe), relTo(root, setupDll)));
				const QString wrapper = dataPath(dataDir, arch == 0x8664 ? "setup/setup_x64.exe" : "setup/setup_arm64.exe");
				QString e;
				if (wrapper.isEmpty() || !copyFileOver(wrapper, setupExe, &e)) {
					proto::log(QStringLiteral("Could not create '%1' bypass wrapper %2").arg(relTo(root, setupExe), e));
					// Put the original back, rather than leave media without a setup.exe
					::rename(setupDll.toUtf8().constData(), setupExe.toUtf8().constData());
				} else {
					proto::log(QStringLiteral("Created '%1' bypass wrapper").arg(relTo(root, setupExe)));
					mark(setupExe);
					mark(setupDll);
				}
			}
		}
	}
	if (proto::cancelled()) {
		*error = "Cancelled";
		return false;
	}

	QStringList updates;  // wimlib update commands for boot.wim
	QTemporaryDir tmp(QDir::tempPath() + "/isolx-wue-XXXXXX");
	if (!tmp.isValid()) {
		*error = "Could not create a temporary directory";
		return false;
	}
	const QString bootWim = ciPath(root, "sources/boot.wim");
	int wimIndex = 2;
	const bool useBootWim = (flags & (UNATTEND_WINPE_SETUP_MASK | UNATTEND_USE_MS2023_BOOTLOADERS)) != 0;
	if (useBootWim) {
		if (wimlibImagex().isEmpty()) {
			*error = "wimlib-imagex is needed to customize boot.wim (package 'wimtools' or 'wimlib')";
			return false;
		}
		const int count = wimImageCount(bootWim);
		if (count == 0) {
			*error = QStringLiteral("Could not open '%1'").arg(relTo(root, bootWim));
			return false;
		}
		// Some "unofficial" ISOs have a modified boot.wim that doesn't have Windows Setup at index 2
		if (count < 2) {
			proto::log("WARNING: This image appears to be an UNOFFICIAL Windows ISO!");
			proto::log("isoLX recommends that you only use OFFICIAL retail Microsoft Windows images.");
			wimIndex = 1;
		}
	}

	if (!unattendXml.isEmpty()) {
		if (flags & UNATTEND_WINPE_SETUP_MASK) {
			// With a windowsPE section, the answer file goes to the root of boot.wim as
			// Autounattend.xml, and setup copies it to %WINDIR%\Panther\unattend.xml
			const QString xml = tmp.filePath("unattend.xml");
			if (!writeWhole(xml, unattendXml, error))
				return false;
			updates << QStringLiteral("add '%1' '/Autounattend.xml'").arg(xml);
			proto::log(QStringLiteral("Added 'Autounattend.xml' to '%1'").arg(relTo(root, bootWim)));
		} else {
			// Without a windowsPE section, Autounattend.xml is not carried over to
			// %WINDIR%\Panther (Rufus #1981): use \sources\$OEM$\$$\Panther\unattend.xml,
			// which setup copies into %WINDIR%
			const QString dir = ciPath(root, "sources") + "/$OEM$/$$/Panther";
			if (!QDir().mkpath(dir)) {
				*error = QStringLiteral("Could not create directory '%1'").arg(relTo(root, dir));
				return false;
			}
			if (!writeWhole(dir + "/unattend.xml", unattendXml, error))
				return false;
			proto::log(QStringLiteral("Created '%1'").arg(relTo(root, dir + "/unattend.xml")));
		}
	}
	proto::progress(proto::OP_PATCH, 30, "Applying Windows customization");

	if ((flags & UNATTEND_USE_MS2023_BOOTLOADERS) && !(flags & UNATTEND_WINDOWS_TO_GO)) {
		const QString ex = tmp.filePath("ex");
		QDir().mkpath(ex);
		QString e;
		int replaced = 0;
		if (!runWimlib({ "extract", bootWim, QString::number(wimIndex), "/Windows/Boot/EFI_EX", "/Windows/Boot/Fonts_EX",
		                 "--dest-dir=" + ex, "--no-acls", "--no-attributes" }, {},
		               patchProgress(30, 40, "Extracting 2023 signed bootloaders"), &e)) {
			proto::log("Could not extract 2023 signed UEFI bootloaders - Ignoring option");
		} else {
			// Fonts: efi/microsoft/boot/fonts/xyz.ttf <- Fonts_EX/xyz_EX.ttf
			const QString fontsEx = ciPath(ex, "Fonts_EX");
			const QString fontsDir = ciPath(root, "efi/microsoft/boot/fonts");
			QDirIterator it(fontsEx, QDir::Files);
			while (it.hasNext()) {
				const QString f = it.next();
				const QString dst = ciPath(fontsDir, QFileInfo(f).fileName().remove("_EX"));
				if (!QFileInfo::exists(QFileInfo(dst).path()))
					QDir().mkpath(QFileInfo(dst).path());
				if (!copyFileOver(f, dst, &e)) {
					proto::log("WARNING: " + e);
				} else {
					replaced++;
					mark(dst);
				}
			}
			// /efi/boot/boot###.efi <- bootmgfw_EX.efi (the first one found)
			const QString bootmgfw = ciPath(ex, "EFI_EX/bootmgfw_EX.efi");
			for (int i = 1; i < kArchMax; i++) {
				const QString dst = ciPath(root, QStringLiteral("efi/boot/boot%1.efi").arg(kEfiArchname[i]));
				if (!QFileInfo::exists(dst))
					continue;
				if (!copyFileOver(bootmgfw, dst, &e)) {
					proto::log(QStringLiteral("WARNING: Could not replace 'boot%1.efi': %2").arg(kEfiArchname[i], e));
				} else {
					replaced++;
					mark(dst);
				}
				break;
			}
			// /bootmgr.efi <- bootmgr_EX.efi (26H2 doesn't have one)
			const QString bootmgr = ciPath(ex, "EFI_EX/bootmgr_EX.efi");
			if (QFileInfo::exists(bootmgr)) {
				const QString dst = ciPath(root, "bootmgr.efi");
				if (!copyFileOver(bootmgr, dst, &e)) {
					proto::log("WARNING: Could not replace 'bootmgr.efi': " + e);
				} else {
					replaced++;
					mark(dst);
				}
			}
			if (replaced != 0) {
				proto::log(QStringLiteral("Replaced %1 EFI bootloader files with 'Windows UEFI CA 2023' compatible versions.").arg(replaced));
				proto::log("Note that to boot this media, you must have a system where the 'Windows UEFI CA 2023'");
				proto::log("Secure Boot certificate has been installed.");
			}
		}
	}
	proto::progress(proto::OP_PATCH, 60, "Applying Windows customization");

	if (!updates.isEmpty()) {
		proto::log(QStringLiteral("Updating '%1[%2]'...").arg(relTo(root, bootWim)).arg(wimIndex));
		// --unsafe-compact: like Rufus, keep boot.wim where it is on the disk (unfragmented)
		// rather than rewrite it (because of the AMI NTFS driver bug with fragmented files)
		if (!runWimlib({ "update", bootWim, QString::number(wimIndex), "--unsafe-compact" },
		               (updates.join('\n') + '\n').toUtf8(), patchProgress(60, 99, "Updating boot.wim"), error)) {
			*error = QStringLiteral("Failed to update %1: %2").arg(relTo(root, bootWim), *error);
			return false;
		}
		mark(bootWim);
	}
	proto::progress(proto::OP_PATCH, 100, "Applying Windows customization");
	return true;
}

bool updateMd5Sum(const QString& root, const ImageReport& img, bool validate,
                  const QList<QPair<QString, QByteArray>>& created, const ModifiedFiles& modified,
                  QString* error, const QString& dataDir)
{
	if (!img.hasMd5sum && !validate)
		return true;
	const bool creating = !created.isEmpty();
	const QString name = (creating || img.hasMd5sum != 2) ? QStringLiteral("md5sum.txt") : QStringLiteral("MD5SUMS");
	const QString path = creating ? root + "/" + name : ciPath(root, name);

	QByteArray data;
	if (creating) {
		for (const auto& c : created)
			data += c.second + "  ./" + c.first.mid(c.first.startsWith('/') ? 1 : 0).toUtf8() + "\n";
		proto::log(QStringLiteral("Created: %1 (%2 entries)").arg(relTo(root, path)).arg(created.size()));
	} else {
		QFile f(path);
		if (!f.exists() || f.size() == 0 || f.size() > 64 * 1024 * 1024)
			return true;
		if (!f.open(QIODevice::ReadOnly)) {
			*error = QStringLiteral("Could not read '%1'").arg(path);
			return false;
		}
		data = f.readAll();
	}

	// Lines are "<32 hex> <space>[space|*]./path"
	static const QRegularExpression lineRe(QStringLiteral("^([0-9a-fA-F]{32})([ \\t]+\\*?)(\\./)?(.*)$"));
	QList<QByteArray> lines = data.split('\n');
	if (!lines.isEmpty() && lines.last().isEmpty())
		lines.removeLast();
	auto findLine = [&](const QString& rel) -> int {
		const QString r = rel.mid(rel.startsWith('/') ? 1 : 0);
		for (int i = 0; i < lines.size(); i++) {
			const auto m = lineRe.match(QString::fromUtf8(lines[i]).remove('\r'));
			if (m.hasMatch() && m.captured(4).compare(r, Qt::CaseInsensitive) == 0)
				return i;
		}
		return -1;
	};

	bool header = true;
	for (const QString& rel : modified.paths) {
		int i = findLine(rel);
		if (i < 0) {
			// Files we added (setup.dll) must be listed for the validation to cover them
			if (!validate || !QFileInfo::exists(root + rel))
				continue;
			lines << "00000000000000000000000000000000  ./" + rel.mid(1).toUtf8();
			i = (int)lines.size() - 1;
		}
		if (header) {
			proto::log(QStringLiteral("Updating %1:").arg(relTo(root, path)));
			header = false;
		}
		proto::log(QStringLiteral("● %1").arg(rel));
		const QByteArray sum = md5File(root + rel);
		if (sum.size() != 32) {
			proto::log("  Could not hash the file - Ignored");
			continue;
		}
		lines[i].replace(0, 32, sum);
	}

	if (validate) {
		// The uefi-md5sum bootloaders: they check the media, then chain to boot###_original.efi
		for (int a = 1; a < kArchMax; a++) {
			const QString bl = ciPath(root, QStringLiteral("efi/boot/boot%1.efi").arg(kEfiArchname[a]));
			if (!QFileInfo::exists(bl))
				continue;
			const QString res = dataPath(dataDir, QStringLiteral("md5/boot%1.efi").arg(kEfiArchname[a]));
			const QString orig = bl.left(bl.size() - 4) + "_original.efi";
			if (res.isEmpty() || !QFileInfo::exists(res) ||
			    ::rename(bl.toUtf8().constData(), orig.toUtf8().constData()) != 0) {
				proto::log(QStringLiteral("Could not rename: %1 → %2").arg(relTo(root, bl), relTo(root, orig)));
				continue;
			}
			proto::log(QStringLiteral("Renamed: %1 → %2").arg(relTo(root, bl), relTo(root, orig)));
			QString e;
			if (!copyFileOver(res, bl, &e)) {
				proto::log(QStringLiteral("Could not create '%1': %2").arg(relTo(root, bl), e));
				QFile::remove(bl);
				::rename(orig.toUtf8().constData(), bl.toUtf8().constData());
				continue;
			}
			proto::log(QStringLiteral("Created: %1 (%2)").arg(relTo(root, bl), formatSize((uint64_t)QFileInfo(bl).size())));
			// Its entry now describes the original
			const int i = findLine(relTo(root, bl));
			if (i >= 0 && lines[i].toLower().endsWith(".efi"))
				lines[i] = lines[i].left(lines[i].size() - 4) + "_original.efi";
		}
		// The total size of the listed files, for the bootloader's progress
		uint64_t total = 0;
		for (int i = (int)lines.size() - 1; i >= 0; i--) {
			if (lines[i].startsWith("# md5sum_totalbytes")) {
				lines.removeAt(i);
				continue;
			}
			const auto m = lineRe.match(QString::fromUtf8(lines[i]).remove('\r'));
			if (m.hasMatch())
				total += (uint64_t)QFileInfo(ciPath(root, m.captured(4))).size();
		}
		lines.prepend(QStringLiteral("# md5sum_totalbytes = 0x%1").arg(total, 0, 16).toUtf8());
	}

	return writeWhole(path, lines.join('\n') + '\n', error);
}

}  // namespace isolx
