/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2013-2026 Pete Batard (Rufus wue.c: SetupWinToGo)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WinToGo.h"
#include "PartitionTable.h"
#include "Protocol.h"
#include "RegHive.h"
#include "WinCustomize.h"

#include "core/Unattend.h"
#include "core/Util.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QUuid>

namespace isolx {

namespace {

// Well known objects of a boot configuration store
constexpr const char* kBootMgr = "{9dea862c-5cdd-4e70-acc1-f32b344d4795}";
constexpr const char* kGlobalSettings = "{7ea2e1ac-2e61-4728-aaa3-896d9d0a9f0e}";
constexpr const char* kLoaderSettings = "{6efb52bf-1766-41db-a6b3-0ee5eff72bd7}";

template <typename T>
void append(QByteArray& b, T v)
{
	for (size_t i = 0; i < sizeof(T); i++)
		b.append((char)((uint64_t)v >> (8 * i)));
}

// An object of the store, and its elements
class BcdObject {
public:
	BcdObject(RegKey& objects, const QString& guid, uint32_t type) : m_key(objects.sub(guid))
	{
		m_key.sub("Description").setDword("Type", type);
		m_key.sub("Elements");
	}
	void device(const char* id, const BcdPartition& p) { element(id).setBinary("Element", bcdDevice(p)); }
	void string(const char* id, const QString& s) { element(id).setString("Element", s); }
	void objects(const char* id, const QStringList& l) { element(id).setStrings("Element", l); }
	void boolean(const char* id, bool on) { element(id).setBinary("Element", QByteArray(1, on ? '\1' : '\0')); }
	void integer(const char* id, uint64_t v)
	{
		QByteArray b;
		append<uint64_t>(b, v);
		element(id).setBinary("Element", b);
	}

private:
	RegKey& element(const char* id) { return m_key.sub("Elements").sub(QLatin1String(id)); }
	RegKey& m_key;
};

// Copies a directory over another one. A missing source is not an error.
bool copyTree(const QString& from, const QString& to, int* files, QString* error)
{
	if (!QFileInfo(from).isDir())
		return true;
	QDirIterator it(from, QDir::Files | QDir::Hidden | QDir::System, QDirIterator::Subdirectories);
	while (it.hasNext()) {
		const QString src = it.next();
		const QString dst = to + src.mid(from.size());
		if (!QDir().mkpath(QFileInfo(dst).path())) {
			*error = QStringLiteral("Could not create the directory of '%1'").arg(dst);
			return false;
		}
		if (!copyFileOver(src, dst, error))
			return false;
		(*files)++;
	}
	return true;
}

// bootx64.efi and the like, from the <ARCH> of the image
QString efiBootName(const QString& wimArch)
{
	switch (wimArch.toInt()) {
	case 0: return QStringLiteral("bootia32.efi");
	case 5: return QStringLiteral("bootarm.efi");
	case 12: return QStringLiteral("bootaa64.efi");
	default: return QStringLiteral("bootx64.efi");
	}
}

BcdPartition bcdPartition(const PartitionLayout& layout, const QString& role)
{
	const PartitionSpec& p = layout.parts[(size_t)layout.indexOf(role)];
	BcdPartition b;
	b.gpt = layout.scheme == PS_GPT;
	b.partitionGuid = p.uniqueGuid;
	b.diskGuid = layout.diskGuid;
	b.offset = p.startLba * layout.sectorSize;
	b.diskSignature = layout.diskSignature;
	return b;
}

bool writeStore(const QString& path, const BcdOptions& o, QString* error)
{
	QFile f(path);
	const QByteArray store = buildBcdStore(o);
	if (!QDir().mkpath(QFileInfo(path).path()) || !f.open(QIODevice::WriteOnly) || f.write(store) != store.size() || !f.flush()) {
		*error = QStringLiteral("Could not write the boot configuration '%1': %2").arg(path, f.errorString());
		return false;
	}
	return true;
}

}  // namespace

QByteArray bcdDevice(const BcdPartition& p)
{
	QByteArray b(16, '\0');     // no additional options
	append<uint32_t>(b, 6);     // a partition, by its identifiers
	append<uint32_t>(b, 0);
	append<uint32_t>(b, 0x48);  // the length from the type on
	append<uint32_t>(b, 0);
	if (p.gpt) {
		b += p.partitionGuid.left(16).leftJustified(16, '\0');
	} else {
		append<uint64_t>(b, p.offset);
		append<uint64_t>(b, 0);
	}
	append<uint32_t>(b, 0);              // on a hard disk
	append<uint32_t>(b, p.gpt ? 0 : 1);  // GPT or MBR
	if (p.gpt) {
		b += p.diskGuid.left(16).leftJustified(16, '\0');
	} else {
		append<uint32_t>(b, p.diskSignature);
		b += QByteArray(12, '\0');
	}
	b += QByteArray(16, '\0');
	return b;
}

// What "bcdboot" creates, without the memory tester and the resume application: a drive that
// goes from one computer to another must not resume from a hibernation file
QByteArray buildBcdStore(const BcdOptions& o)
{
	RegKey root;
	root.name = "NewStoreRoot";
	RegKey& description = root.sub("Description");
	description.setString("KeyName", "BCD00000000");
	description.setDword("System", 1);
	description.setDword("TreatAsSystem", 1);
	// The keys are filled one after the other: a reference does not survive the next sub()
	RegKey objects;
	objects.name = "Objects";
	const QString loader = QUuid::createUuid().toString();
	{
		BcdObject b(objects, kBootMgr, 0x10100002);
		b.device("11000001", o.boot);
		if (o.efi)
			b.string("12000002", "\\EFI\\Microsoft\\Boot\\bootmgfw.efi");
		b.string("12000004", "Windows Boot Manager");
		b.string("12000005", o.locale);
		b.objects("14000006", { kGlobalSettings });
		b.string("23000003", loader);
		b.objects("24000001", { loader });
		b.integer("25000004", 30);  // timeout, with more than one entry
	}
	{
		BcdObject b(objects, loader, 0x10200003);
		b.device("11000001", o.windows);
		b.string("12000002", o.efi ? "\\Windows\\system32\\winload.efi" : "\\Windows\\system32\\winload.exe");
		b.string("12000004", o.description);
		b.string("12000005", o.locale);
		b.objects("14000006", { kLoaderSettings });
		b.boolean("16000009", false);  // no recovery environment, as in Rufus
		if (o.efi)
			b.boolean("16000060", true);  // isolatedcontext
		b.device("21000001", o.windows);
		b.string("22000002", "\\Windows");
		b.integer("25000020", 0);  // nx OptIn
		if (o.winPe) {
			b.boolean("26000010", true);  // detecthal
			b.boolean("26000022", true);  // winpe
		} else {
			b.integer("250000c2", 1);  // bootmenupolicy Standard
		}
	}
	BcdObject(objects, kGlobalSettings, 0x20100000);
	{
		BcdObject b(objects, kLoaderSettings, 0x20200003);
		b.objects("14000006", { kGlobalSettings });
	}
	root.subkeys.push_back(objects);
	return buildHive(root, "BCD");
}

bool applyWindowsImage(const WinToGoRequest& r, QString* error)
{
	proto::progress(proto::OP_FILE_COPY, 0, "Applying Windows image...");
	proto::status("Applying Windows image...");
	IsoMount iso;
	if (!iso.mount(r.image, error))
		return false;
	const QString wim = iso.path(r.wimPath);
	auto onPct = [](int pct) {
		proto::progress(proto::OP_FILE_COPY, pct, "Applying Windows image");
	};
	return runWimlib({ "apply", wim, QString::number(r.imageIndex), r.windowsPartition }, {}, onPct, error,
	                 "Extracting file data");
}

bool installWindowsBoot(const WinToGoRequest& r, const PartitionLayout& layout, const WimImage& windows,
                        const QString& windowsDir, const QString& espDir, QString* error)
{
	proto::progress(proto::OP_FIX_MBR, 50, "Installing the Windows boot files");
	const QString win = ciPath(windowsDir, "Windows"), boot = ciPath(win, "Boot");
	const QString efiRoot = espDir.isEmpty() ? windowsDir : espDir;
	const QString bootRole = espDir.isEmpty() ? QStringLiteral("main") : QStringLiteral("esp");
	BcdOptions o;
	o.boot = bcdPartition(layout, bootRole);
	o.windows = bcdPartition(layout, "main");
	o.description = windows.label();
	o.winPe = windows.editionId.compare("WindowsPE", Qt::CaseInsensitive) == 0;
	if (!windows.languages.isEmpty())
		o.locale = windows.languages.first();

	// UEFI
	int files = 0;
	const QString msBoot = efiRoot + "/EFI/Microsoft/Boot";
	if (!QFileInfo::exists(ciPath(boot, "EFI/bootmgfw.efi"))) {
		*error = "This Windows image has no UEFI boot files (Windows/Boot/EFI/bootmgfw.efi)";
		return false;
	}
	if (!copyTree(ciPath(boot, "EFI"), msBoot, &files, error) ||
	    !copyTree(ciPath(boot, "Fonts"), msBoot + "/Fonts", &files, error) ||
	    !copyTree(ciPath(boot, "Resources"), msBoot + "/Resources", &files, error))
		return false;
	if (r.flags & UNATTEND_USE_MS2023_BOOTLOADERS) {
		// bcdboot /bootex: the same files, signed with the 2023 certificate
		int replaced = 0;
		for (const char* name : { "bootmgfw", "bootmgr" }) {
			const QString ex = ciPath(boot, QStringLiteral("EFI_EX/%1_EX.efi").arg(QLatin1String(name)));
			if (!QFileInfo::exists(ex))
				continue;
			if (!copyFileOver(ex, ciPath(msBoot, QStringLiteral("%1.efi").arg(QLatin1String(name))), error))
				return false;
			replaced++;
		}
		proto::log(replaced ? QStringLiteral("Using the 'Windows UEFI CA 2023' boot files")
		                    : QStringLiteral("This image has no 'Windows UEFI CA 2023' boot files - Ignoring option"));
	}
	QDir().mkpath(efiRoot + "/EFI/Boot");
	if (!copyFileOver(ciPath(msBoot, "bootmgfw.efi"), efiRoot + "/EFI/Boot/" + efiBootName(windows.arch), error))
		return false;
	o.efi = true;
	if (!writeStore(msBoot + "/BCD", o, error))
		return false;

	// BIOS, from the Windows partition
	const QString pcat = ciPath(boot, "PCAT");
	if (espDir.isEmpty() && QFileInfo::exists(ciPath(pcat, "bootmgr"))) {
		if (!copyTree(pcat, windowsDir + "/Boot", &files, error) ||
		    !copyTree(ciPath(boot, "Fonts"), windowsDir + "/Boot/Fonts", &files, error) ||
		    !copyTree(ciPath(boot, "Resources"), windowsDir + "/Boot/Resources", &files, error) ||
		    !copyFileOver(ciPath(pcat, "bootmgr"), windowsDir + "/bootmgr", error))
			return false;
		const QString bootnxt = ciPath(pcat, "bootnxt");
		if (QFileInfo::exists(bootnxt) && !copyFileOver(bootnxt, windowsDir + "/BOOTNXT", error))
			return false;
		o.efi = false;
		if (!writeStore(windowsDir + "/Boot/BCD", o, error))
			return false;
	}
	proto::log(QStringLiteral("Installed the Windows boot files (%1) and boot configuration").arg(files));

	if (r.flags & UNATTEND_OFFLINE_INTERNAL_DRIVES) {
		// dism would set this from the answer file, before the first boot
		QString e;
		const QString hive = ciPath(win, "System32/config/SYSTEM");
		if (changeHiveDword(hive, "ControlSet001\\Services\\partmgr\\Parameters", "SanPolicy", 4, &e))
			proto::log("The internal disks will stay offline");
		else
			proto::log(QStringLiteral("The internal disks will be offline after the first start of Windows (%1)").arg(e));
	}
	if (!r.unattendXml.isEmpty()) {
		const QString panther = ciPath(win, "Panther");
		QFile f(panther + "/unattend.xml");
		if (!QDir().mkpath(panther) || !f.open(QIODevice::WriteOnly) || f.write(r.unattendXml) != r.unattendXml.size() || !f.flush()) {
			*error = QStringLiteral("Could not create 'Windows/Panther/unattend.xml': %1").arg(f.errorString());
			return false;
		}
		proto::log("Added 'Windows/Panther/unattend.xml'");
	}
	return true;
}

}  // namespace isolx
