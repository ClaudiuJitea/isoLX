// SPDX-License-Identifier: GPL-3.0-or-later
#include "TestImages.h"

#include "helper/BlockDevice.h"
#include "helper/ImageWriter.h"
#include "helper/IsoExtractor.h"
#include "helper/PartitionTable.h"
#include "helper/RegHive.h"
#include "helper/Verify.h"
#include "helper/WinCustomize.h"
#include "helper/WinToGo.h"

#include <QCryptographicHash>
#include <QTemporaryDir>
#include <QTest>

using namespace isolx;
using namespace testimages;

class TestHelper : public QObject {
	Q_OBJECT
	QTemporaryDir m_dir;
	QString path(const QString& n) const { return m_dir.filePath(n); }

	static QByteArray noise(int size)
	{
		QByteArray b;
		for (int i = 0; b.size() < size; i++)
			b += QCryptographicHash::hash(QByteArray::number(i), QCryptographicHash::Sha512);
		return b.left(size);
	}

	static LayoutRequest request(int scheme, uint64_t size)
	{
		LayoutRequest r;
		r.scheme = scheme;
		r.diskSize = size;
		r.sectorSize = 512;
		r.fs = FS_FAT32;
		r.bootable = true;
		return r;
	}

	// Inside of the disk, in order, no overlap
	static bool isSane(const PartitionLayout& l)
	{
		uint64_t end = 1;
		for (const PartitionSpec& p : l.parts) {
			if (p.startLba < end || p.sizeLba == 0)
				return false;
			end = p.startLba + p.sizeLba;
		}
		return end <= l.totalSectors;
	}

private slots:
	void writeAndVerifyAnImage()
	{
		// Several blocks and a tail that is not a whole sector, on a file in place of a drive
		const QByteArray img = noise(9 * 1024 * 1024 + 700);
		QVERIFY(put(path("a.img"), img) && put(path("dev"), QByteArray(16 * 1024 * 1024, '\x55')));
		QString e;
		QList<BlockDigest> digests;
		BlockDevice d;
		QVERIFY2(d.open(path("dev"), &e), qPrintable(e));
		QVERIFY2(writeImage(d, path("a.img"), "", &digests, &e), qPrintable(e));
		QVERIFY2(verifyBlocks(path("dev"), digests, &e), qPrintable(e));
		QCOMPARE(get(path("dev")).left(img.size()), img);
		QFile f(path("dev"));
		QVERIFY(f.open(QIODevice::ReadWrite) && f.seek(5000000));
		char c = 0;
		QVERIFY(f.getChar(&c) && f.seek(5000000) && f.putChar((char)(c ^ 1)));
		f.close();
		QVERIFY(!verifyBlocks(path("dev"), digests, &e));  // one bit
	}

	void verifyExtractedFiles()
	{
		QVERIFY(put(path("v/a"), "abc"));
		QHash<QString, QByteArray> h{ { "/a", QCryptographicHash::hash("abc", QCryptographicHash::Md5).toHex() } };
		QString e;
		QVERIFY2(verifyFiles(path("v"), h, &e), qPrintable(e));
		h["/missing"] = "00";
		QVERIFY(!verifyFiles(path("v"), h, &e));
	}

	void layouts()
	{
		QString e;
		for (uint64_t size : { 256ull << 20, 7803174912ull, 64ull << 30, 1000204886016ull })
			for (int scheme : { (int)PS_MBR, (int)PS_GPT }) {
				LayoutRequest r = request(scheme, size);
				r.uefiNtfsSize = 1 << 20;
				PartitionLayout l;
				QVERIFY2(computeLayout(r, &l, &e), qPrintable(e));
				QVERIFY(isSane(l));
				QCOMPARE(l.indexOf("main"), 0);
				QCOMPARE(l.parts[0].startLba, 2048ull);
				QCOMPARE(l.indexOf("uefi-ntfs"), 1);
			}
	}

	void oldBiosLayout()
	{
		// As Rufus: the first partition after two "tracks" rounded up to the cluster size, and
		// a partition of one track at the end
		LayoutRequest r = request(PS_MBR, 7803174912ull);
		r.oldBiosFixes = true;
		r.clusterSize = 4096;
		PartitionLayout l;
		QString e;
		QVERIFY2(computeLayout(r, &l, &e), qPrintable(e));
		QVERIFY(isSane(l));
		QCOMPARE(l.parts[0].startLba, 128ull);
		QCOMPARE(l.parts[0].sizeLba % 8, 0ull);
		QCOMPARE((int)l.parts.size(), 2);
		QCOMPARE((int)l.parts[1].mbrType, 0xEA);
		QCOMPARE(l.parts[1].sizeLba, 63ull);
		QCOMPARE(l.parts[1].startLba % 63, 0ull);
		// With a UEFI:NTFS partition there already is a second one
		r.uefiNtfsSize = 1 << 20;
		QVERIFY(computeLayout(r, &l, &e) && isSane(l));
		QCOMPARE(l.indexOf("compat"), -1);
	}

	void windowsToGoLayout()
	{
		LayoutRequest r = request(PS_GPT, 64ull << 30);
		r.fs = FS_NTFS;
		r.espSize = 260ull << 20;
		r.msrSize = 128ull << 20;
		PartitionLayout l;
		QString e;
		QVERIFY2(computeLayout(r, &l, &e), qPrintable(e));
		QVERIFY(isSane(l));
		QCOMPARE(l.indexOf("esp"), 0);
		QCOMPARE(l.indexOf("msr"), 1);
		QCOMPARE(l.indexOf("main"), 2);
		QCOMPARE((int)l.diskGuid.size(), 16);
		// The identifiers that the boot configuration uses are the ones on the disk
		bool found = false;
		for (const DiskWrite& w : buildPartitionTable(l))
			found = found || w.second.contains(l.diskGuid);
		QVERIFY(found);
	}

	void bcdDeviceElement()
	{
		BcdPartition p;
		p.offset = 0x100000;
		p.diskSignature = 0x11223344;
		const QByteArray mbr = bcdDevice(p);
		QCOMPARE((int)mbr.size(), 88);
		QCOMPARE(mbr.mid(16, 16).toHex(), QByteArray("06000000000000004800000000000000"));
		QCOMPARE(mbr.mid(32, 16).toHex(), QByteArray("00001000000000000000000000000000"));
		QCOMPARE(mbr.mid(48, 12).toHex(), QByteArray("000000000100000044332211"));
		p.gpt = true;
		p.partitionGuid = QByteArray(16, '\x11');
		p.diskGuid = QByteArray(16, '\x22');
		const QByteArray gpt = bcdDevice(p);
		QCOMPARE((int)gpt.size(), 88);
		QCOMPARE(gpt.mid(32, 16), p.partitionGuid);
		QCOMPARE(gpt.mid(48, 8), QByteArray(8, '\0'));
		QCOMPARE(gpt.mid(56, 16), p.diskGuid);
	}

	void registryHive()
	{
		RegKey root;
		root.name = "ROOT";
		// More than one hive bin, and names that sort differently
		for (int i = 0; i < 60; i++) {
			RegKey& k = root.sub("ControlSet001").sub("Services").sub(QStringLiteral("svc%1").arg(i * 7 % 60));
			k.setDword("Start", (uint32_t)i);
			k.setBinary("Blob", noise(200 + i));
			k.setString("ImagePath", "\\Windows\\x.exe");
		}
		const QByteArray hive = buildHive(root, "SYSTEM");
		QCOMPARE(hive.left(4), QByteArray("regf"));
		QCOMPARE(hive.size() % 4096, 0);
		QVERIFY(put(path("SYSTEM"), hive));
		QString e;
		QVERIFY2(changeHiveDword(path("SYSTEM"), "controlset001\\services\\SVC7", "start", 0xAABBCCDD, &e), qPrintable(e));
		const QByteArray after = get(path("SYSTEM"));
		int changed = 0;
		for (int i = 0; i < hive.size(); i++)
			changed += hive[i] != after[i];
		QCOMPARE(changed, 4);
		QVERIFY(!changeHiveDword(path("SYSTEM"), "ControlSet001\\Services\\none", "Start", 1, &e));
		QVERIFY(!changeHiveDword(path("SYSTEM"), "ControlSet001\\Services\\svc7", "Blob", 1, &e));
		// Not a hive, or one with changes that wait in its logs
		QVERIFY(put(path("junk"), noise(20000)));
		QVERIFY(!changeHiveDword(path("junk"), "ControlSet001", "Start", 1, &e));
		QByteArray dirty = hive;
		dirty[4] = 9;
		QVERIFY(put(path("dirty"), dirty));
		QVERIFY(!changeHiveDword(path("dirty"), "ControlSet001\\Services\\svc7", "Start", 1, &e));
		for (int cut : { 5000, 9000, 20000 }) {  // damaged: an error, not a crash
			QVERIFY(put(path("cut"), hive.left(cut)));
			changeHiveDword(path("cut"), "ControlSet001\\Services\\svc7", "Start", 1, &e);
		}
	}

	void isoCannotWriteOutsideOfTheDrive()
	{
		if (isoTool().isEmpty())
			QSKIP("genisoimage is not installed");
		QVERIFY(put(path("evil/..Xescape.txt"), "out\n") && put(path("evil/fine.txt"), "in\n"));
		QVERIFY(QFile::link("../../outside", path("evil/dir")));
		QVERIFY(QDir().mkpath(path("outside")) && makeIso(path("evil"), path("evil.iso")));
		QByteArray iso = get(path("evil.iso"));
		QByteArray wide, wideNew;
		for (char c : QByteArray("..Xescape.txt")) {
			wide += QByteArray(1, '\0') + c;
			wideNew += QByteArray(1, '\0') + (c == 'X' ? '/' : c);
		}
		iso.replace("..Xescape.txt", "../escape.txt").replace(wide, wideNew);
		QVERIFY(iso.contains("../escape.txt") && put(path("evil.iso"), iso));
		ExtractOptions o;
		o.fs = FS_EXT4;
		o.totalBytes = 1000;
		ExtractStats st;
		QString e;
		QVERIFY(QDir().mkpath(path("x/target")));
		extractIso(path("evil.iso"), path("x/target"), o, &st, &e);
		QVERIFY(!QFile::exists(path("x/escape.txt")));
		QVERIFY(!QFileInfo(path("x/target/dir")).isSymLink());
		QCOMPARE(get(path("x/target/fine.txt")), QByteArray("in\n"));
	}

	void splitWimParts()
	{
		if (wimlibImagex().isEmpty())
			QSKIP("wimlib-imagex is not installed");
		QVERIFY(QDir().mkpath(path("parts")));
		for (int i = 0; i < 6; i++)
			QVERIFY(put(path("tree/f%1").arg(i), QCryptographicHash::hash(QByteArray::number(i), QCryptographicHash::Sha512) + noise(1500000 + i)));
		QVERIFY(run(wimlibImagex(), { "capture", path("tree"), path("i.wim"), "x", "--compress=none" }));
		QVERIFY(run(wimlibImagex(), { "split", path("i.wim"), path("parts/install.swm"), "3" }));
		QVERIFY(QFile::exists(path("parts/install2.swm")));
		QString e;
		QVERIFY2(verifySplitWim(path("parts/install.swm"), &e), qPrintable(e));
		if (!isoTool().isEmpty()) {
			// The way a FAT32 drive gets them, with a limit that is easier to reach than 4 GB
			QVERIFY(QDir().mkpath(path("setup/sources")) && QDir().mkpath(path("fat")));
			QVERIFY(QFile::copy(path("i.wim"), path("setup/sources/install.wim")) && makeIso(path("setup"), path("setup.iso")));
			ExtractOptions o;
			o.fs = FS_FAT32;
			o.splitInstallWim = true;
			o.splitThreshold = 1000000;
			const QString wim = path("i.wim");
			o.splitWim = [&wim](const QString&, const QString& swm, uint64_t size, const std::function<void(int)>& pct, QString* err) {
				return splitWim(wim, swm, 3, size, pct, err);
			};
			ExtractStats st;
			QVERIFY2(extractIso(path("setup.iso"), path("fat"), o, &st, &e), qPrintable(e));
			QCOMPARE(st.splitWims, QStringList{ "/sources/install.swm" });
			QVERIFY(!QFile::exists(path("fat/sources/install.wim")));
			QVERIFY2(verifySplitWim(path("fat") + st.splitWims.first(), &e), qPrintable(e));
		}
		QFile f(path("parts/install2.swm"));
		QVERIFY(f.open(QIODevice::ReadWrite) && f.seek(f.size() / 2) && f.write("damage") == 6);
		f.close();
		QVERIFY(!verifySplitWim(path("parts/install.swm"), &e));
		QVERIFY(QFile::remove(path("parts/install2.swm")));
		QVERIFY(!verifySplitWim(path("parts/install.swm"), &e));
	}
};

QTEST_GUILESS_MAIN(TestHelper)
#include "test_helper.moc"
