// SPDX-License-Identifier: GPL-3.0-or-later
//
// Drives the main window: which controls are offered, and which job reaches the helper.
#include "FakeDevices.h"
#include "TestImages.h"

#include "app/HashDialog.h"
#include "app/LogDialog.h"
#include "app/MainWindow.h"
#include "app/SettingsDialog.h"
#include "app/Theme.h"
#include "app/WueDialog.h"
#include "core/Types.h"

#include <QtTest>
#include <QtWidgets>

#include <unistd.h>

using namespace isolx;
using namespace testimages;

namespace {

DeviceInfo usb(const QString& name, uint64_t size, const QString& label)
{
	DeviceInfo d;
	d.name = name;
	d.devPath = "/dev/" + name;
	d.vendor = "SanDisk";
	d.model = "Ultra";
	d.serial = "S" + name;
	d.bus = "usb";
	d.size = size;
	d.removable = d.isUsb = true;
	d.ptType = "dos";
	d.label = label;
	PartitionInfo p;
	p.name = name + "1";
	p.devPath = "/dev/" + p.name;
	p.fsType = "vfat";
	p.label = label;
	p.mountPoint = "/media/user/<b>" + label;
	p.size = size - 1048576;
	d.partitions << p;
	return d;
}

}  // namespace

class TestGui : public QObject {
	Q_OBJECT
	QTemporaryDir m_dir;
	MainWindow* w = nullptr;
	QTimer m_clicker;
	QStringList m_boxes;  // the message boxes that were shown
	QString m_press;      // the button to press in them
	QProgressBar* m_bar = nullptr;
	QPushButton* m_start = nullptr;

	QString path(const QString& n) const { return m_dir.filePath(n); }
	void mode(const char* m) { QVERIFY(put(path("mode"), m)); }
	QJsonObject job() const { return QJsonDocument::fromJson(get(path("job.json"))).object(); }
	QString status() const { return w->statusBar()->findChildren<QLabel*>().first()->text(); }
	QCheckBox* check(const QString& t) const
	{
		for (auto* b : w->findChildren<QCheckBox*>())
			if (b->text().startsWith(t))
				return b;
		return nullptr;
	}
	QComboBox* comboWith(const QString& item) const
	{
		for (auto* c : w->findChildren<QComboBox*>())
			for (int i = 0; i < c->count(); i++)
				if (c->itemText(i).contains(item))
					return c;
		return nullptr;
	}
	QPushButton* button(const QString& t) const
	{
		for (auto* b : w->findChildren<QPushButton*>())
			if (b->text().compare(t, Qt::CaseInsensitive) == 0)
				return b;
		return nullptr;
	}
	void key(const QKeySequence& k)
	{
		for (auto* s : w->findChildren<QShortcut*>())
			if (s->key() == k)
				emit s->activated();
	}
	bool load(const QString& image)
	{
		w->preselect(image, "/dev/sdb");
		return QTest::qWaitFor([&] { return w->currentImagePath() == image && m_start->isEnabled(); });
	}
	// Presses START and waits for the end of the operation
	void run(const char* m)
	{
		m_boxes.clear();
		QFile::remove(path("job.json"));
		mode(m);
		m_start->click();
		QTRY_VERIFY(m_start->isEnabled());
	}

private slots:
	void initTestCase()
	{
		// As root there is no pkexec to replace: the real helper would run
		if (geteuid() == 0)
			QSKIP("This test does not run as root");
		if (isoTool().isEmpty())
			QSKIP("genisoimage is not installed");
		// Its own settings, and a pkexec that does nothing
		qputenv("XDG_CONFIG_HOME", path("config").toUtf8());
		qputenv("XDG_STATE_HOME", path("state").toUtf8());
		qputenv("FAKE_DIR", m_dir.path().toUtf8());
		QVERIFY(QFile::copy(TEST_DIR "/fake-pkexec.sh", path("pkexec")));
		qputenv("PATH", m_dir.path().toUtf8() + ":" + qgetenv("PATH"));
		QCoreApplication::setOrganizationName("isoLX");
		QCoreApplication::setApplicationName("isoLX");
		QVERIFY(makeLiveIso(path("w"), path("live.iso")));
		theme::apply(*qApp, theme::Mode::Dark);
		connect(&m_clicker, &QTimer::timeout, this, [this] {
			auto* m = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
			if (!m)
				return;
			m_boxes << m->windowTitle() + "|" + m->text() + "|" + m->informativeText();
			for (auto* b : m->buttons())
				if (b->text().remove('&').compare(m_press, Qt::CaseInsensitive) == 0)
					return b->click();
			m->reject();
		});
		m_clicker.start(20);
		w = new MainWindow;
		w->show();
		m_bar = w->findChild<QProgressBar*>();
		m_start = button("START");
		QVERIFY(m_bar && m_start);
	}
	void cleanupTestCase() { delete w; }
	void init()
	{
		m_boxes.clear();
		m_press = "OK";
	}

	void saysWhatIsMissing()
	{
		QVERIFY(!m_start->isEnabled());
		QCOMPARE(m_bar->format(), QString("Connect a USB drive"));
		g_devices = { usb("sdb", 31004295168ull, "MYDATA"), usb("sdc", 8004295168ull, "OTHER") };
		key(QKeySequence::Refresh);
		QTRY_COMPARE(m_bar->format(), QString("Select a disk or ISO image"));
		w->preselect(path("live.iso"), "/dev/sdz");  // not there: no other drive is chosen instead
		QTRY_COMPARE(m_bar->format(), QString("Select a drive"));
		QVERIFY(!m_start->isEnabled());
		QVERIFY(load(path("live.iso")));
		QCOMPARE(m_bar->format(), QString("READY"));
	}

	void choicesSurviveADeviceEvent()
	{
		QComboBox* cluster = comboWith("ytes");
		QVERIFY(cluster && cluster->count() > 1);
		const int other = cluster->currentIndex() ? 0 : 1;
		cluster->setCurrentIndex(other);
		g_devices[0].partitions[0].mountPoint = "/elsewhere/<b>MYDATA";
		emit w->findChild<DeviceMonitor*>()->devicesChanged();
		QTest::qWait(50);
		QCOMPARE(cluster->currentIndex(), other);
	}

	void eraseIsConfirmed()
	{
		m_press = "Cancel";
		QFile::remove(path("job.json"));
		mode("ok");
		m_start->click();
		QTRY_VERIFY(!m_boxes.isEmpty());
		QVERIFY(m_boxes.last().contains("&lt;b&gt;MYDATA"));  // a label is never HTML
		QVERIFY(!QFile::exists(path("job.json")));
	}

	void optionsReachTheHelper()
	{
		check("Verify the drive")->setChecked(true);
		check("Create extended")->setChecked(true);
		QCheckBox* oldBios = check("Add fixes for old BIOSes");
		QVERIFY(oldBios && !oldBios->isEnabled());  // this image does not boot with a BIOS
		QSettings().setValue("ejectWhenDone", true);
		int last = 0;
		bool back = false;
		auto c = connect(m_bar, &QProgressBar::valueChanged, this, [&](int v) {
			back = back || v < last;
			last = v;
		});
		run("ok");
		disconnect(c);
		QVERIFY(!back);
		QVERIFY(status().startsWith("DONE"));
		const QJsonObject j = job();
		QCOMPARE(j["device"].toString(), QString("/dev/sdb"));
		QVERIFY(j["verifyWrite"].toBool() && j["extendedLabel"].toBool() && j["ejectWhenDone"].toBool());
		QVERIFY(!j["oldBiosFixes"].toBool());
		QCOMPARE(j["winToGoIndex"].toInt(), 0);
		QSettings().remove("ejectWhenDone");
	}

	void oldBiosFixes()
	{
		QComboBox* boot = comboWith("FreeDOS");
		boot->setCurrentIndex(boot->findText("FreeDOS"));
		QCheckBox* oldBios = check("Add fixes for old BIOSes");
		QTRY_VERIFY(oldBios->isEnabled());
		oldBios->click();
		run("ok");
		QVERIFY(job()["oldBiosFixes"].toBool());
		QCOMPARE(job()["partitionScheme"].toInt(), (int)PS_MBR);
		// The choice is kept while it does not apply
		boot->setCurrentIndex(boot->findText("Non bootable"));
		QTRY_VERIFY(!oldBios->isEnabled() && !oldBios->isChecked());
		boot->setCurrentIndex(boot->findText("FreeDOS"));
		QTRY_VERIFY(oldBios->isEnabled() && oldBios->isChecked());
		oldBios->click();
		boot->setCurrentIndex(1);
	}

	void endings()
	{
		QVERIFY(load(path("live.iso")));
		run("dismissed");  // the password dialog: not an error
		QCOMPARE(m_boxes.size(), 1);
		QVERIFY(status().startsWith("Not started"));
		run("fail");
		QTRY_VERIFY(m_boxes.value(1).contains("offset 42"));
		QCOMPARE(m_bar->format(), QString("Failed"));
		run("crash");
		QTRY_VERIFY(m_boxes.value(1).contains("crashed"));
		m_boxes.clear();
		mode("slow");
		m_start->click();
		QTRY_VERIFY(m_bar->value() > 300);
		QVERIFY(!w->openRequest(path("live.iso"), QString()));  // from another process: not now
		m_press = "Yes";
		button("CANCEL")->click();
		QTRY_VERIFY(m_start->isEnabled());
		QCOMPARE(m_bar->format(), QString("Cancelled"));
	}

	void noRequestUnderAQuestion()
	{
		bool taken = true;
		QTimer::singleShot(0, this, [&] { taken = w->openRequest(path("other.iso"), "/dev/sdc"); });
		QDialog d(w);
		QTimer::singleShot(100, &d, &QDialog::accept);
		d.exec();
		QVERIFY(!taken);
		QVERIFY(w->openRequest(QString(), QString()));
	}

	void imagesThatCannotBeWritten()
	{
		m_press = "Close";
		QVERIFY(QFile::copy(path("live.iso"), path("on-target.iso")) && load(path("on-target.iso")));
		m_start->click();
		QTRY_VERIFY(m_boxes.value(0).startsWith("Unsupported image location"));
		m_boxes.clear();
		QVERIFY(QFile::copy(path("live.iso"), path("moving.iso")) && load(path("moving.iso")));
		QFile::remove(path("moving.iso"));
		m_start->click();
		QTRY_VERIFY(m_boxes.value(0).contains("Unable to open or read"));
		m_boxes.clear();
		QVERIFY(put(path("short.iso"), get(path("live.iso")).left(2 * 1024 * 1024)));
		w->preselect(path("short.iso"), QString());
		QTRY_VERIFY(m_boxes.value(0).startsWith("Truncated ISO detected"));
		// Two quick choices: the last one wins
		w->preselect(path("short.iso"), QString());
		QVERIFY(load(path("live.iso")));
	}

	void windowsToGo()
	{
		if (!makeWindowsIso(path("w"), path("windows.iso")))
			QSKIP("wimlib-imagex is not installed");
		QVERIFY(load(path("windows.iso")));
		QComboBox* option = comboWith("Windows To Go");
		QVERIFY(option && option->isVisible());
		QCOMPARE(option->currentIndex(), 0);
		if (!comboWith("NTFS"))
			QSKIP("mkfs.ntfs is not installed");
		option->setCurrentIndex(1);
		QVERIFY(!check("Verify the drive")->isEnabled());
		// The dialog: the second edition, and the internal disks offline
		QTimer t;
		QStringList offered;
		connect(&t, &QTimer::timeout, this, [&] {
			auto* d = qobject_cast<WueDialog*>(QApplication::activeModalWidget());
			if (!d)
				return;
			for (auto* b : d->findChildren<QCheckBox*>()) {
				offered << b->text();
				b->setChecked(b->text().startsWith("Prevent Windows To Go"));
			}
			d->findChildren<QComboBox*>().first()->setCurrentIndex(1);
			d->accept();
		});
		t.start(20);
		run("ok");
		const QJsonObject j = job();
		QCOMPARE(j["winToGoIndex"].toInt(), 2);
		QCOMPARE(j["fs"].toInt(), (int)FS_NTFS);
		QVERIFY(!j["verifyWrite"].toBool());
		QVERIFY(j["unattendXml"].toString().contains("SanPolicy"));
		QVERIFY(!offered.filter("Prevent Windows To Go").isEmpty());
		QVERIFY(offered.filter("Secure Boot and TPM").isEmpty() && offered.filter("BitLocker").isEmpty());
		// Another image starts with the standard installation again
		QVERIFY(load(path("live.iso")));
		QVERIFY(!option->isVisible() && option->currentIndex() == 0);
		QVERIFY(check("Verify the drive")->isEnabled());
	}

	void aFailedSaveKeepsTheOldImage()
	{
		m_press = "Yes";
		const QString img = path("old.img");
		QVERIFY(put(img, "PRECIOUS"));
		QToolButton* saveButton = nullptr;
		for (auto* b : w->findChildren<QToolButton*>())
			if (b->toolTip().startsWith("Save the drive"))
				saveButton = b;
		QVERIFY(saveButton);
		QTimer t;
		connect(&t, &QTimer::timeout, this, [&] {
			auto* f = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
			if (!f)
				return;
			f->setOption(QFileDialog::DontConfirmOverwrite);
			f->findChild<QLineEdit*>("fileNameEdit")->setText(img);
			f->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Save)->click();
		});
		t.start(20);
		for (const char* m : { "dismissed", "savefail", "saveok" }) {
			mode(m);
			saveButton->click();
			QTRY_VERIFY(m_start->isEnabled());
			QTest::qWait(100);
			QCOMPARE(get(img), QByteArray(qstrcmp(m, "saveok") == 0 ? "NEWIMAGE\n" : "PRECIOUS"));
			QVERIFY(!QFile::exists(img + ".isolx-part"));
		}
	}

	void settings()
	{
		check("List USB")->setChecked(true);
		QTimer::singleShot(150, this, [] {
			auto* d = qobject_cast<SettingsDialog*>(QApplication::activeModalWidget());
			QVERIFY(d);
			for (auto* c : d->findChildren<QComboBox*>())
				if (c->findText("Light") >= 0)
					c->setCurrentText("Light");
			for (auto* c : d->findChildren<QCheckBox*>())
				if (c->text().startsWith("Eject the drive"))
					c->setChecked(true);
			d->accept();
		});
		key(QKeySequence("Ctrl+,"));
		QVERIFY(check("List USB")->isChecked());
		QVERIFY(!theme::isDark());
		QVERIFY(QSettings().value("ejectWhenDone").toBool());
	}

	void log()
	{
		QVERIFY(w->logDialog()->text().contains("Operation completed"));
	}
};

QTEST_MAIN(TestGui)
#include "test_gui.moc"
