// SPDX-License-Identifier: GPL-3.0-or-later
#include "TestImages.h"

#include "core/Checksum.h"
#include "core/DeviceManager.h"
#include "core/ImageScanner.h"
#include "core/Job.h"
#include "core/Localization.h"
#include "core/Rules.h"
#include "core/Unattend.h"
#include "core/Util.h"

#include <QTemporaryDir>
#include <QTest>
#include <QXmlStreamReader>

using namespace isolx;
using namespace testimages;

class TestCore : public QObject {
	Q_OBJECT
	QTemporaryDir m_dir;
	QString path(const QString& n) const { return m_dir.filePath(n); }

	static Job isoJob()
	{
		Job j;
		j.mode = Job::Mode::IsoExtract;
		j.bootType = BT_IMAGE;
		j.device = "/dev/sdz";
		j.expectedSize = 8ull << 30;
		j.imagePath = "/tmp/x.iso";
		j.partitionScheme = PS_MBR;
		j.targetSystem = TT_BIOS;
		j.fs = FS_FAT32;
		return j;
	}

private slots:
	void jobKeepsItsOptions()
	{
		Job j = isoJob(), k;
		j.verifyWrite = j.extendedLabel = j.oldBiosFixes = j.ejectWhenDone = true;
		QString e;
		QVERIFY2(Job::fromJson(j.toJson(), &k, &e), qPrintable(e));
		QVERIFY(k.verifyWrite && k.extendedLabel && k.oldBiosFixes && k.ejectWhenDone);
		QCOMPARE(k.expectedSize, j.expectedSize);
	}

	void jobRefusesWhatCannotWork()
	{
		QString e;
		Job k;
		Job j = isoJob();
		j.device = "/dev/../etc/passwd";
		QVERIFY(!Job::fromJson(j.toJson(), &k, &e));
		j = isoJob();
		j.oldBiosFixes = true;
		j.partitionScheme = PS_GPT;
		j.targetSystem = TT_UEFI;
		QVERIFY(!Job::fromJson(j.toJson(), &k, &e));
		j = isoJob();
		j.winToGoIndex = 1;  // needs NTFS
		QVERIFY(!Job::fromJson(j.toJson(), &k, &e));
		j.fs = FS_NTFS;
		QVERIFY2(Job::fromJson(j.toJson(), &k, &e), qPrintable(e));
		j.winToGoIndex = -1;
		QVERIFY(!Job::fromJson(j.toJson(), &k, &e));
		j = isoJob();
		j.unattendFlags = UNATTEND_NO_DATA_COLLECTION;  // without an answer file
		QVERIFY(!Job::fromJson(j.toJson(), &k, &e));
	}

	void oldBiosFixesAreForBiosAndMbr()
	{
		RulesContext c;
		c.bootType = BT_FREEDOS;
		QVERIFY(oldBiosFixesApplicable(c, PS_MBR, TT_BIOS));
		QVERIFY(!oldBiosFixesApplicable(c, PS_GPT, TT_BIOS));
		QVERIFY(!oldBiosFixesApplicable(c, PS_MBR, TT_UEFI));
		c.bootType = BT_NON_BOOTABLE;
		QVERIFY(!oldBiosFixesApplicable(c, PS_MBR, TT_BIOS));
		c.bootType = BT_IMAGE;
		QVERIFY(!oldBiosFixesApplicable(c, PS_MBR, TT_BIOS));
	}

	void checksumText()
	{
		const QString h256(64, 'a'), other(64, '1');
		QCOMPARE(parseExpectedHash(h256, "x.iso").type, (int)HASH_SHA256);
		QCOMPARE(parseExpectedHash(" " + QString(32, 'C') + " ", "x.iso").hex, QString(32, 'c'));
		QVERIFY(!parseExpectedHash("hello", "x.iso").isValid());
		QVERIFY(!parseExpectedHash(QString(50, 'a'), "x.iso").isValid());
		const QString list = other + " *other.iso\n" + h256 + " *x.iso\n" + other + "  x.iso.zsync\n";
		QCOMPARE(parseExpectedHash(list, "x.iso").hex, h256);
		QVERIFY(!parseExpectedHash(list, "none.iso").isValid());
		QCOMPARE(parseExpectedHash("SHA256 (x.iso) = " + h256 + "\n", "x.iso", true).hex, h256);
		QVERIFY(!parseExpectedHash(h256, "x.iso", true).isValid());
		QVERIFY(!parseExpectedHash(h256 + "  old-x.iso", "x.iso", true).isValid());
	}

	void checksumFiles()
	{
		QVERIFY(put(path("a.img"), "x") && put(path("a.img.sha256"), QByteArray(64, 'a') + "\n"));
		QCOMPARE(findChecksumFile(path("a.img")).source, QString("a.img.sha256"));
		QVERIFY(put(path("SHA512SUMS"), QByteArray(128, 'b') + "  a.img\n"));
		QCOMPARE(findChecksumFile(path("a.img")).type, (int)HASH_SHA512);  // the strongest one
	}

	void translations()
	{
		LocFile loc, own;
		QString e;
		QVERIFY2(loc.load(findDataFile("loc/rufus.loc"), &e), qPrintable(e));
		QVERIFY2(own.load(findDataFile("loc/isolx.loc"), &e), qPrintable(e));
		const QStringList before = loc.keysForEnglish("Start");
		QVERIFY(!before.isEmpty() && loc.keysForEnglish("Connect a USB drive").isEmpty());
		QVERIFY2(loc.merge(findDataFile("loc/isolx.loc"), &e), qPrintable(e));
		QCOMPARE(loc.keysForEnglish("Start"), before);
		QCOMPARE(own.languages().size(), loc.languages().size());
		for (const LocLanguage& l : loc.languages()) {
			const LocLanguage* o = own.language(l.code);
			QVERIFY2(o, qPrintable(l.code));
			QCOMPARE(o->strings.size(), own.language("en-US")->strings.size());
			for (const QString& s : o->strings)
				QVERIFY2(!s.trimmed().isEmpty(), qPrintable(l.code));
		}
		LocTranslator t(&loc, "de-DE");
		QCOMPARE(t.translate("", "Select a drive"), QString("Laufwerk auswählen"));
		QCOMPARE(t.translate("", "Not a string of isoLX"), QString());
	}

	void answerFile()
	{
		UnattendOptions o;
		o.arch = 2;
		o.flags = UNATTEND_WINDOWS_TO_GO | UNATTEND_OFFLINE_INTERNAL_DRIVES;
		QStringList log;
		const QByteArray xml = createUnattendXml(o, &log);
		QVERIFY(xml.contains("<SanPolicy>4</SanPolicy>") && xml.contains("/v SanPolicy /t REG_DWORD /d 4"));
		o.flags = UNATTEND_NO_DATA_COLLECTION | UNATTEND_NO_ONLINE_ACCOUNT | UNATTEND_QOL_ENHANCEMENTS;
		const QByteArray other = createUnattendXml(o, &log);
		QVERIFY(!other.contains("SanPolicy"));
		for (const QByteArray& x : { xml, other }) {
			QXmlStreamReader r(x);
			while (!r.atEnd())
				r.readNext();
			QVERIFY2(!r.hasError(), qPrintable(r.errorString()));
		}
	}

	void scanImages()
	{
		if (isoTool().isEmpty())
			QSKIP("genisoimage is not installed");
		QVERIFY(makeLiveIso(path("w"), path("live.iso")));
		ImageReport r;
		QString e;
		QVERIFY2(scanImage(path("live.iso"), &r, &e), qPrintable(e));
		QVERIFY(r.isIso && r.isEfiBootable() && !r.missingBytes);
		// A download that stopped half way
		QVERIFY(put(path("short.iso"), get(path("live.iso")).left(2 * 1024 * 1024)));
		ImageReport s;
		QVERIFY(scanImage(path("short.iso"), &s, &e));
		QVERIFY(s.missingBytes > 0);
	}

	void scanWindows()
	{
		if (isoTool().isEmpty() || !makeWindowsIso(path("w"), path("windows.iso")))
			QSKIP("genisoimage or wimlib-imagex is not installed");
		ImageReport r;
		QString e;
		QVERIFY2(scanImage(path("windows.iso"), &r, &e), qPrintable(e));
		QVERIFY(r.hasWinToGo() && r.isWindows11());
		QCOMPARE(r.wimImages.size(), 2);
		QCOMPARE(r.wimImages[1].index, 2);
		QVERIFY(r.wimImages[1].totalBytes >= 5000);
		RulesContext c;
		c.hasDevice = c.windowsToGo = true;
		c.diskSize = 64ull << 30;
		c.image = &r;
		int fs = 0;
		allowedFileSystems(c, TT_UEFI, &fs);
		QCOMPARE((int)extraPartitions(c, FS_NTFS, TT_UEFI, false, 0), (int)(XP_ESP | XP_MSR));
	}

	void paths()
	{
		QCOMPARE(formatDuration(100 * 3600 + 5), QString("100:00:05"));
		qputenv("XDG_STATE_HOME", "relative");  // the specification: ignore it
		QCOMPARE(stateDir(), QDir::homePath() + "/.local/state/isolx");
		qputenv("XDG_STATE_HOME", "/x");
		QCOMPARE(stateDir(), QString("/x/isolx"));
		QVERIFY(isMmcHardwareArea("mmcblk0boot0") && !isMmcHardwareArea("mmcblk0") && !isMmcHardwareArea("mmcblk0p1"));
	}
};

QTEST_GUILESS_MAIN(TestCore)
#include "test_core.moc"
