/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2025 Pete Batard (Rufus rufus.c, ui.c: main dialog behaviour)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "MainWindow.h"
#include "AboutDialog.h"
#include "HashDialog.h"
#include "Downloader.h"
#include "WueDialog.h"
#include "core/Unattend.h"
#include "core/Localization.h"
#include "SettingsDialog.h"
#include "Theme.h"
#include "UpdateChecker.h"
#include "LogDialog.h"

#include "core/ImageScanner.h"
#include "core/BadBlocks.h"
#include "core/BootFiles.h"
#include "core/DosLocale.h"
#include "core/Log.h"
#include "core/Util.h"

#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QMimeData>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpressionValidator>
#include <QScreen>
#include <QScrollArea>
#include <QScrollBar>
#include <QSettings>
#include <QActionGroup>
#include <QMenu>
#include <QSlider>
#include <QSignalBlocker>
#include <QStorageInfo>
#include <QShortcut>
#include <QStatusBar>
#include <QStyle>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <cstdio>

namespace isolx {


namespace {

constexpr const char* kImageFilter =
	"Disk images (*.iso *.img *.bin *.raw *.dd *.vhd *.vhdx *.gz *.xz *.zst *.bz2 *.zip *.lzma);;"
	"ISO images (*.iso);;All files (*)";

void setComboToData(QComboBox* c, const QVariant& data)
{
	const int i = c->findData(data);
	if (i >= 0)
		c->setCurrentIndex(i);
}

int comboData(const QComboBox* c, int def = -1)
{
	return c->currentIndex() >= 0 ? c->currentData().toInt() : def;
}

// The form scrolls when the screen is too short for it. Its size hint is the whole form.
class FormScroll : public QScrollArea {
public:
	explicit FormScroll(std::function<void()> contentChanged) : m_contentChanged(std::move(contentChanged))
	{
		setWidgetResizable(true);
		setFrameShape(QFrame::NoFrame);
		setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		setFocusPolicy(Qt::NoFocus);
	}
	QSize sizeHint() const override { return widget() ? widget()->sizeHint() : QScrollArea::sizeHint(); }
	QSize minimumSizeHint() const override
	{
		const int w = widget() ? widget()->minimumSizeHint().width() : 0;
		return { w + verticalScrollBar()->sizeHint().width(), 140 };
	}

protected:
	bool eventFilter(QObject* o, QEvent* e) override
	{
		if (o == widget() && e->type() == QEvent::LayoutRequest) {
			updateGeometry();
			m_contentChanged();
		}
		return QScrollArea::eventFilter(o, e);
	}

private:
	std::function<void()> m_contentChanged;
};

// The wheel scrolls the form: it must never change the drive or an option under the pointer
class WheelGuard : public QObject {
public:
	using QObject::QObject;
	bool eventFilter(QObject* o, QEvent* e) override
	{
		if (e->type() != QEvent::Wheel)
			return QObject::eventFilter(o, e);
		e->ignore();  // the parent gets it
		return true;
	}
};

// The properties of a drive that the options depend on
QString driveKey(const DeviceInfo& d)
{
	return QStringList{ d.devPath, d.description(), d.serial, d.label, d.ptType, QString::number(d.size),
		QString::number(d.sectorSize), QString::number(d.readOnly) }.join('\x1f');
}

// Everything that is shown about it
QString deviceKey(const DeviceInfo& d)
{
	QStringList k{ driveKey(d) };
	for (const PartitionInfo& p : d.partitions)
		k << p.name << p.fsType << p.label << p.mountPoint << QString::number(p.size);
	return k.join('\x1f');
}

QString partitionText(const PartitionInfo& p)
{
	QStringList about;
	if (!p.fsType.isEmpty())
		about << p.fsType;
	about << formatSize(p.size, true);
	if (!p.mountPoint.isEmpty())
		about << QObject::tr("mounted on %1").arg(p.mountPoint);
	return QStringLiteral("%1 %2 (%3)").arg(p.name, p.label, about.join(", ")).simplified();
}

}  // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent)
{
	setWindowTitle(QStringLiteral("isoLX %1").arg(ISOLX_VERSION));
	setWindowIcon(theme::appIcon());
	setAcceptDrops(true);

	m_logDialog = new LogDialog(this);
	m_runner = new HelperRunner(this);
	m_monitor = new DeviceMonitor(this);
	m_updates = new UpdateChecker(this);
	connect(m_updates, &UpdateChecker::status, this, [this](const QString& t) {
		if (!m_busy)
			m_statusText->setText(t);
	});

	// All isoLX log messages, from any thread, go to the log dialog
	setLogSink([this](const QString& m) {
		QMetaObject::invokeMethod(m_logDialog, "append", Qt::QueuedConnection, Q_ARG(QString, m));
		if (isolx::verbose())
			fprintf(stderr, "%s\n", m.toUtf8().constData());
	});

	buildUi();
	setupShortcuts();
	loadSettings();

	logInfo(QStringLiteral("isoLX %1 (Qt %2)").arg(ISOLX_VERSION, qVersion()));
	QStringList missing;
	m_fsMask = detectAvailableFileSystems(&missing);
	if (!missing.isEmpty())
		logInfo(QStringLiteral("Missing file system tools (some file systems will not be offered): %1").arg(missing.join(", ")));
	if (findHelper().isEmpty())
		logInfo("WARNING: isolx-helper was not found: writing to drives will not work");

	connect(m_monitor, &DeviceMonitor::devicesChanged, this, [this] { refreshDevices(); });
	connect(&m_scanWatcher, &QFutureWatcher<ScanResult>::finished, this, &MainWindow::onScanFinished);
	connect(m_runner, &HelperRunner::logLine, m_logDialog, &LogDialog::append);
	connect(m_runner, &HelperRunner::statusText, m_statusText, &QLabel::setText);
	connect(m_runner, &HelperRunner::progress, this, &MainWindow::onHelperProgress);
	connect(m_runner, &HelperRunner::finished, this, &MainWindow::onHelperFinished);
	connect(m_runner, &HelperRunner::question, this, &MainWindow::onHelperQuestion);
	m_elapsedTimer.setInterval(1000);
	connect(&m_elapsedTimer, &QTimer::timeout, this, &MainWindow::updateElapsed);

	updateBootSelection();
	refreshDevices();
	// The saved width, and the height of the content
	const int width = QSettings().value("windowWidth").toInt();
	const QSize hint = sizeHint();
	m_fittedHeight = hint.height();
	const QRect avail = screen()->availableGeometry();
	resize(qBound(minimumSizeHint().width(), qMax(width, hint.width()), avail.width()), qMin(hint.height(), avail.height() - 48));
}

MainWindow::~MainWindow()
{
	m_scanCancel = true;
	m_scanWatcher.waitForFinished();
	setLogSink(nullptr);
}

// ---------------------------------------------------------------------------
// UI construction (mirrors IDD_DIALOG in rufus.rc)
// ---------------------------------------------------------------------------

QWidget* MainWindow::sectionHeader(const QString& title)
{
	auto* w = new QWidget;
	auto* h = new QHBoxLayout(w);
	h->setContentsMargins(0, 8, 0, 2);
	h->setSpacing(10);
	// A small capitalized, letter-spaced title and a hairline, as in modern desktop apps
	auto* l = new QLabel(title);
	l->setObjectName("sectionTitle");
	QFont f = l->font();
	f.setWeight(QFont::DemiBold);
	f.setPointSizeF(f.pointSizeF() * 0.85);
	f.setCapitalization(QFont::AllUppercase);
	f.setLetterSpacing(QFont::AbsoluteSpacing, 1.2);
	l->setFont(f);
	auto* line = new QFrame;
	line->setObjectName("sectionLine");
	line->setFrameShape(QFrame::NoFrame);
	line->setFixedHeight(1);
	h->addWidget(l);
	h->addWidget(line, 1, Qt::AlignVCenter);
	return w;
}

void MainWindow::buildUi()
{
	// The options scroll; the status and the buttons below are always visible
	auto* central = new QWidget(this);
	auto* outer = new QVBoxLayout(central);
	outer->setSpacing(0);
	outer->setContentsMargins(0, 0, 0, 0);
	auto* form = new QWidget;
	form->setObjectName("form");
	auto* v = new QVBoxLayout(form);
	v->setSpacing(5);
	v->setContentsMargins(18, 8, 18, 4);

	auto small = [](const QString& t) {
		auto* l = new QLabel(t);
		l->setObjectName("fieldLabel");
		return l;
	};
	// Rufus's "Show %s" / "Hide %s" toggles
	auto toggle = [this](const QString& subject) {
		auto* b = new QToolButton(this);
		b->setObjectName("disclosure");
		b->setText(lmsg(121, "Show %s").arg(subject));
		b->setCheckable(true);
		b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
		b->setIcon(theme::icon("chevron-right"));
		b->setIconSize(QSize(14, 14));
		b->setAutoRaise(true);
		b->setCursor(Qt::PointingHandCursor);
		connect(b, &QToolButton::toggled, b, [b, subject](bool on) {
			b->setIcon(theme::icon(on ? "chevron-down" : "chevron-right"));
			b->setText(on ? lmsg(122, "Hide %s").arg(subject) : lmsg(121, "Show %s").arg(subject));
		});
		return b;
	};
	auto iconButton = [](QToolButton* b, const char* icon) {
		b->setObjectName("iconButton");
		b->setIcon(theme::icon(QLatin1String(icon)));
		b->setIconSize(QSize(18, 18));
	};

	// ---------------------------------------------------- Drive Properties
	v->addWidget(sectionHeader(tr("Drive Properties")));
	auto* deviceLabel = small(tr("Device"));
	v->addWidget(deviceLabel);
	{
		auto* row = new QHBoxLayout;
		m_device = new QComboBox;
		m_device->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
		m_device->setMinimumContentsLength(30);
		deviceLabel->setBuddy(m_device);
		m_saveBtn = new QToolButton;
		iconButton(m_saveBtn, "save");
		m_saveBtn->setToolTip(tr("Save the drive to an image (VHDX, VHD or raw)"));
		m_saveBtn->setAccessibleName(m_saveBtn->toolTip());
		m_saveBtn->setEnabled(false);
		row->addWidget(m_device, 1);
		row->addWidget(m_saveBtn);
		v->addLayout(row);
	}
	auto* bootLabel = small(tr("Boot selection"));
	v->addWidget(bootLabel);
	{
		auto* row = new QHBoxLayout;
		m_boot = new QComboBox;
		m_boot->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
		m_boot->setMinimumContentsLength(24);
		bootLabel->setBuddy(m_boot);
		m_hashBtn = new QToolButton;
		iconButton(m_hashBtn, "hash");
		m_hashBtn->setToolTip(tr("Compute image checksums"));
		m_hashBtn->setAccessibleName(m_hashBtn->toolTip());
		m_selectBtn = new QPushButton(tr("SELECT"));
		m_selectBtn->setToolTip(tr("Select an image file, or drop one on this window (Ctrl+O)"));
		row->addWidget(m_boot, 1);
		row->addWidget(m_hashBtn);
		row->addWidget(m_selectBtn);
		v->addLayout(row);
		// The buttons beside the combo boxes take the combo box height, square for the icon buttons
		m_device->ensurePolished();
		const int h = m_device->sizeHint().height();
		m_saveBtn->setFixedSize(h, h);
		m_hashBtn->setFixedSize(h, h);
		m_selectBtn->setFixedHeight(h);
	}
	m_imageOptionRow = new QWidget;
	{
		auto* col = new QVBoxLayout(m_imageOptionRow);
		col->setContentsMargins(0, 0, 0, 0);
		col->addWidget(small(tr("Image option")));
		m_imageOption = new QComboBox;
		m_imageOption->addItem(tr("Standard Windows installation"), IMOP_WIN_STANDARD);
		m_imageOption->addItem(lmsg(118, "Windows To Go"), IMOP_WIN_TO_GO);
		m_imageOption->setToolTip(tr("Windows To Go is a Windows that runs from the drive, without being installed on the computer"));
		col->addWidget(m_imageOption);
	}
	v->addWidget(m_imageOptionRow);
	m_persistRow = new QWidget;
	{
		auto* col = new QVBoxLayout(m_persistRow);
		col->setContentsMargins(0, 0, 0, 0);
		col->addWidget(small(tr("Persistent partition size")));
		auto* row = new QHBoxLayout;
		m_persistSlider = new QSlider(Qt::Horizontal);
		m_persistSize = new QLineEdit;
		m_persistSize->setAlignment(Qt::AlignRight);
		m_persistSize->ensurePolished();
		m_persistSize->setFixedWidth(qMax(128, 32 + m_persistSize->fontMetrics().horizontalAdvance(
			QStringLiteral("0 (%1)").arg(lmsg(124, "No persistence")))));
		m_persistSize->setValidator(new QRegularExpressionValidator(QRegularExpression("[0-9]{0,9}"), m_persistSize));
		m_persistUnits = new QComboBox;
		const QString tip = tr("Set the size of the persistent partition for live USB media. Setting the size to 0 "
		                       "disables the persistent partition.");
		m_persistSlider->setToolTip(tip);
		m_persistSize->setToolTip(tip);
		for (QWidget* w : { static_cast<QWidget*>(m_persistSlider), static_cast<QWidget*>(m_persistSize),
		                    static_cast<QWidget*>(m_persistUnits) })
			w->setAccessibleName(tr("Persistent partition size"));
		row->addWidget(m_persistSlider, 1);
		row->addWidget(m_persistSize);
		row->addWidget(m_persistUnits);
		col->addLayout(row);
	}
	m_persistRow->setVisible(false);
	v->addWidget(m_persistRow);
	{
		auto* g = new QGridLayout;
		g->setHorizontalSpacing(16);
		auto* partitionLabel = small(tr("Partition scheme"));
		auto* targetLabel = small(tr("Target system"));
		g->addWidget(partitionLabel, 0, 0);
		g->addWidget(targetLabel, 0, 1);
		m_partition = new QComboBox;
		m_target = new QComboBox;
		partitionLabel->setBuddy(m_partition);
		targetLabel->setBuddy(m_target);
		m_target->setToolTip(tr("BIOS (or UEFI-CSM): legacy boot. UEFI (non CSM): modern boot only."));
		g->addWidget(m_partition, 1, 0);
		g->addWidget(m_target, 1, 1);
		g->setColumnStretch(0, 1);
		g->setColumnStretch(1, 1);
		v->addLayout(g);
	}
	m_advDriveToggle = toggle(lmsg(119, "advanced drive properties"));
	v->addWidget(m_advDriveToggle);
	m_advDrive = new QWidget;
	{
		auto* a = new QVBoxLayout(m_advDrive);
		a->setContentsMargins(13, 0, 0, 0);
		m_listUsbHdd = new QCheckBox(tr("List USB Hard Drives"));
		m_listUsbHdd->setToolTip(tr("Also list the drives that look like a hard drive, or the internal memory of this computer. "
			"Check twice before you erase one (Alt+F)"));
		m_uefiValidation = new QCheckBox(tr("Enable runtime UEFI media validation"));
		m_uefiValidation->setToolTip(tr("Install a UEFI bootloader, that will perform MD5Sum file validation of the media"));
		connect(m_uefiValidation, &QCheckBox::clicked, this, [this](bool on) {
			m_validateMd5 = on;
			QSettings().setValue("enableUefiMediaValidation", on);
		});
		m_oldBios = new QCheckBox(tr("Add fixes for old BIOSes (extra partition, align, etc.)"));
		m_oldBios->setToolTip(lmsg(169, "Create an extra hidden partition and try to align partitions boundaries.\n"
			"This can improve boot detection for older BIOSes."));
		connect(m_oldBios, &QCheckBox::clicked, this, [this](bool on) { m_oldBiosFixes = on; });
		a->addWidget(m_listUsbHdd);
		a->addWidget(m_oldBios);
		a->addWidget(m_uefiValidation);
	}
	m_advDrive->setVisible(false);
	v->addWidget(m_advDrive);

	// ------------------------------------------------------ Format Options
	v->addWidget(sectionHeader(tr("Format Options")));
	auto* labelLabel = small(tr("Volume label"));
	v->addWidget(labelLabel);
	m_label = new QLineEdit;
	labelLabel->setBuddy(m_label);
	v->addWidget(m_label);
	m_labelHint = new QLabel;
	m_labelHint->setObjectName("hint");
	m_labelHint->setTextFormat(Qt::PlainText);
	m_labelHint->hide();
	v->addWidget(m_labelHint);
	{
		auto* g = new QGridLayout;
		g->setHorizontalSpacing(16);
		auto* fsLabel = small(tr("File system"));
		auto* clusterLabel = small(tr("Cluster size"));
		g->addWidget(fsLabel, 0, 0);
		g->addWidget(clusterLabel, 0, 1);
		m_fs = new QComboBox;
		m_cluster = new QComboBox;
		fsLabel->setBuddy(m_fs);
		clusterLabel->setBuddy(m_cluster);
		g->addWidget(m_fs, 1, 0);
		g->addWidget(m_cluster, 1, 1);
		g->setColumnStretch(0, 1);
		g->setColumnStretch(1, 1);
		v->addLayout(g);
	}
	v->addSpacing(2);
	m_verify = new QCheckBox(tr("Verify the drive after writing"));
	m_verify->setToolTip(tr("Read everything back from the drive and compare it with the image. This finds worn out and "
		"fake drives, and takes about as long as reading the image from the drive."));
	v->addWidget(m_verify);
	m_advFormatToggle = toggle(lmsg(120, "advanced format options"));
	v->addWidget(m_advFormatToggle);
	m_advFormat = new QWidget;
	{
		auto* a = new QGridLayout(m_advFormat);
		a->setContentsMargins(0, 0, 0, 0);
		a->setHorizontalSpacing(16);
		a->setColumnStretch(0, 1);
		a->setColumnStretch(1, 1);
		// Indented like the advanced drive properties, without moving the second column
		auto indent = [](QWidget* w) {
			auto* box = new QWidget;
			auto* l = new QHBoxLayout(box);
			l->setContentsMargins(13, 0, 0, 0);
			l->addWidget(w);
			return box;
		};
		m_quick = new QCheckBox(tr("Quick format"));
		m_quick->setChecked(true);
		m_extLabel = new QCheckBox(tr("Create extended label and icon files"));
		m_extLabel->setToolTip(tr("Add an autorun.inf with the volume label and an icon, that Windows shows for the drive"));
		m_badBlocks = new QCheckBox(tr("Check device for bad blocks"));
		m_badBlocks->setToolTip(tr("Test the device for bad blocks using a byte pattern. This erases the whole device "
			"and can take hours. It also detects fake drives that report more capacity than they have."));
		m_passes = new QComboBox;
		for (int i = 0; i < kBadBlocksTypes; i++)
			m_passes->addItem(badBlocksPassesName(i), i);
		m_passes->setToolTip(badBlocksPatternTip(0));
		m_passes->setAccessibleName(tr("Check device for bad blocks"));
		m_passes->setEnabled(false);
		connect(m_badBlocks, &QCheckBox::toggled, m_passes, &QWidget::setEnabled);
		connect(m_passes, &QComboBox::currentIndexChanged, this, [this](int i) {
			m_passes->setToolTip(badBlocksPatternTip(std::max(i, 0)));
		});
		a->addWidget(indent(m_quick), 0, 0, 1, 2);
		a->addWidget(indent(m_extLabel), 1, 0, 1, 2);
		a->addWidget(indent(m_badBlocks), 2, 0);
		a->addWidget(m_passes, 2, 1);
	}
	m_advFormat->setVisible(false);
	v->addWidget(m_advFormat);

	v->addStretch(1);
	auto* scroll = new FormScroll([this] { QTimer::singleShot(0, this, &MainWindow::fitHeight); });
	scroll->setWidget(form);
	// The scroll bar takes its place from the margin: the fields stay aligned with the rows below
	QScrollBar* sb = scroll->verticalScrollBar();
	connect(sb, &QScrollBar::rangeChanged, form, [v, sb](int, int max) {
		const int side = max > 0 ? qMax(4, 18 - sb->sizeHint().width()) : 18;
		const bool rtl = sb->isRightToLeft();  // the bar is on the left
		v->setContentsMargins(rtl ? side : 18, 8, rtl ? 18 : side, 4);
	});
	outer->addWidget(scroll, 1);
	auto* guard = new WheelGuard(this);
	for (QComboBox* c : form->findChildren<QComboBox*>())
		c->installEventFilter(guard);
	m_persistSlider->installEventFilter(guard);

	// --------------------------------------------------------------- Status
	auto* bottom = new QWidget;
	v = new QVBoxLayout(bottom);
	v->setSpacing(5);
	v->setContentsMargins(18, 0, 18, 12);
	outer->addWidget(bottom);
	v->addWidget(sectionHeader(tr("Status")));
	m_progress = new QProgressBar;
	m_progress->setRange(0, 1000);
	m_progress->setTextVisible(true);
	m_progress->setAlignment(Qt::AlignCenter);
	m_progress->setMinimumHeight(26);
	v->addWidget(m_progress);
	v->addSpacing(6);
	{
		auto* row = new QHBoxLayout;
		auto mk = [](const char* icon, const QString& tip) {
			auto* b = new QToolButton;
			b->setIcon(theme::icon(QLatin1String(icon)));
			b->setIconSize(QSize(20, 20));
			b->setToolTip(tip);
			b->setAccessibleName(tip);
			b->setAutoRaise(true);
			b->setCursor(Qt::PointingHandCursor);
			return b;
		};
		m_langBtn = mk("globe", lmsg(273, "Change the application language"));
		// Rufus's language menu: every language of rufus.loc
		if (const LocFile* loc = uiLocFile()) {
			auto* menu = new QMenu(m_langBtn);
			auto* group = new QActionGroup(menu);
			for (const LocLanguage& l : loc->languages()) {
				QAction* a = menu->addAction(l.name);
				a->setCheckable(true);
				a->setChecked(l.code == uiLanguage());
				group->addAction(a);
				const QString code = l.code;
				connect(a, &QAction::triggered, this, [this, code] {
					if (m_busy || code == uiLanguage())
						return;
					QSettings().setValue("language", code);
					emit languageChangeRequested(code);
				});
			}
			m_langBtn->setMenu(menu);
			m_langBtn->setPopupMode(QToolButton::InstantPopup);
		} else {
			m_langBtn->setEnabled(false);
		}
		auto* aboutBtn = mk("info", tr("About isoLX") + " (F1)");
		m_settingsBtn = mk("settings", tr("Settings") + " (Ctrl+,)");
		connect(m_settingsBtn, &QToolButton::clicked, this, &MainWindow::showSettings);
		auto* logBtn = mk("log", tr("Show the log (Ctrl+L)"));
		row->addWidget(m_langBtn);
		row->addWidget(aboutBtn);
		row->addWidget(m_settingsBtn);
		row->addWidget(logBtn);
		row->addStretch(1);
		m_start = new QPushButton(tr("START"));
		m_start->setDefault(true);
		m_start->setObjectName("primary");
		m_start->setMinimumWidth(100);
		m_close = new QPushButton(tr("CLOSE"));
		m_close->setMinimumWidth(100);
		row->addWidget(m_start);
		row->addWidget(m_close);
		v->addLayout(row);
		connect(aboutBtn, &QToolButton::clicked, this, [this] { AboutDialog(this).exec(); });
		connect(logBtn, &QToolButton::clicked, this, &MainWindow::showLog);
	}
	setCentralWidget(central);

	m_statusText = new QLabel;
	m_statusTime = new QLabel(QStringLiteral("00:00:00"));
	statusBar()->addWidget(m_statusText, 1);
	statusBar()->addPermanentWidget(m_statusTime);
	setMinimumWidth(480);
	setMinimumHeight(360);

	// Signals
	connect(m_device, &QComboBox::currentIndexChanged, this, [this] {
		if (m_updating)
			return;
		const DeviceInfo* d = currentDevice();
		if (d)
			logInfo(QStringLiteral("Selected device: %1, %2").arg(d->displayName(), d->description()));
		m_resultShown = false;
		m_persistUnit = -1;  // PopulateProperties(): the unit follows the drive size
		updatePartitionAndTarget();
	});
	connect(m_boot, &QComboBox::currentIndexChanged, this, [this] {
		if (m_updating)
			return;
		m_resultShown = false;
		onBootTypeChanged();
	});
	connect(m_imageOption, &QComboBox::currentIndexChanged, this, [this] {
		if (m_updating)
			return;
		m_resultShown = false;
		updatePartitionAndTarget();
	});
	connect(m_selectBtn, &QPushButton::clicked, this, &MainWindow::selectImage);
	connect(m_hashBtn, &QToolButton::clicked, this, &MainWindow::showHashes);
	connect(m_partition, &QComboBox::activated, this, [this] {
		m_selectedPartitionScheme = comboData(m_partition);
		updatePartitionAndTarget(true);
	});
	connect(m_target, &QComboBox::activated, this, [this] { updateFileSystems(); });
	connect(m_persistSlider, &QSlider::valueChanged, this, [this](int pos) {
		if (m_updating)
			return;
		setPersistencePos((uint64_t)pos);
		m_persistenceSize = persistenceBytes((uint64_t)pos, m_persistUnit);
	});
	connect(m_persistSize, &QLineEdit::textEdited, this, [this](const QString& text) {
		m_persistenceSize = text.toULongLong() * MB;
		for (int i = 0; i < m_persistUnit; i++)
			m_persistenceSize *= 1024;
		const uint64_t max = persistenceMax();
		const bool clamped = m_persistenceSize >= max;
		if (clamped)
			m_persistenceSize = max;
		uint64_t pos = m_persistenceSize / MB;
		for (int i = 0; i < m_persistUnit; i++)
			pos /= 1024;
		const QSignalBlocker b(m_persistSlider);
		m_persistSlider->setValue((int)pos);
		if (clamped)
			m_persistSize->setText(QString::number(pos));
	});
	connect(m_persistSize, &QLineEdit::editingFinished, this, [this] {
		if (m_persistenceSize == 0) {
			setPersistencePos(0);
		} else if (m_persistenceSize < kMinExtSize) {
			// The smallest ext partition Rufus creates
			m_persistenceSize = kMinExtSize;
			uint64_t pos = m_persistenceSize / MB;
			for (int i = 0; i < m_persistUnit; i++)
				pos /= 1024;
			const QSignalBlocker b(m_persistSlider);
			m_persistSlider->setValue((int)pos);
			m_persistSize->setText(QString::number(pos));
		}
	});
	connect(m_persistUnits, &QComboBox::activated, this, [this](int unit) {
		if (unit == m_persistUnit)
			return;
		m_persistenceSize = m_persistSize->text().toULongLong() * MB;
		for (int i = 0; i < m_persistUnit; i++)
			m_persistenceSize *= 1024;
		m_persistUnit = unit;
		updatePersistence();
	});
	connect(m_fs, &QComboBox::activated, this, [this] {
		m_selectedFs = comboData(m_fs);
		updateClusterSizes();
		updateLabel();
		updateControlsEnabled();
	});
	connect(m_label, &QLineEdit::textEdited, this, [this] { m_userChangedLabel = true; });
	connect(m_label, &QLineEdit::textChanged, this, &MainWindow::updateLabelHint);
	connect(m_advDriveToggle, &QToolButton::toggled, m_advDrive, &QWidget::setVisible);
	connect(m_advFormatToggle, &QToolButton::toggled, m_advFormat, &QWidget::setVisible);
	connect(m_advDriveToggle, &QToolButton::toggled, this, [this] {
		updateBootSelection();  // Syslinux, GRUB... are listed in advanced mode only
	});
	connect(m_advFormatToggle, &QToolButton::toggled, this, [this] { updateFileSystems(); });
	connect(m_listUsbHdd, &QCheckBox::toggled, this, [this] { refreshDevices(); });
	connect(m_start, &QPushButton::clicked, this, &MainWindow::onStart);
	connect(m_saveBtn, &QToolButton::clicked, this, &MainWindow::onSaveImage);
	connect(m_close, &QPushButton::clicked, this, &MainWindow::onCancelOrClose);
}

void MainWindow::setupShortcuts()
{
	// Most of them change options: they do nothing while a drive is being written
	auto add = [this](const QList<QKeySequence>& keys, const std::function<void()>& run, bool whenBusy = false) {
		for (const QKeySequence& k : keys)
			connect(new QShortcut(k, this), &QShortcut::activated, this, [this, run, whenBusy] {
				if (!m_busy || whenBusy)
					run();
			});
	};
	auto say = [this](bool on, const QString& what) {
		m_statusText->setText(lmsg(on ? 250 : 251, on ? "%s enabled" : "%s disabled").arg(what));
	};
	add({ QKeySequence::Open }, [this] { selectImage(); });
	add({ QKeySequence::Paste }, [this] { pasteImage(); });
	add({ QKeySequence::Refresh }, [this] { refreshDevices(true); });
	add({ QKeySequence("Ctrl+,") }, [this] { showSettings(); });
	add({ QKeySequence("Ctrl+L") }, [this] { showLog(); }, true);
	add({ QKeySequence("F1") }, [this] { AboutDialog(this).exec(); }, true);
	add({ QKeySequence("Ctrl+Q"), QKeySequence("Ctrl+W") }, [this] { close(); }, true);
	// Rufus cheat modes that make sense on Linux
	add({ QKeySequence("Alt+F") }, [this] { m_listUsbHdd->toggle(); });
	add({ QKeySequence("Alt+E") }, [this, say] {
		m_allowDualUefiBios = !m_allowDualUefiBios;
		QSettings().setValue("dualUefiBios", m_allowDualUefiBios);
		say(m_allowDualUefiBios, lmsg(266, "Dual UEFI/BIOS mode"));
		updatePartitionAndTarget();
	});
	add({ QKeySequence("Alt+A") }, [this] {
		m_useCustomMbr = !m_useCustomMbr;
		QSettings().setValue("disableCustomMbr", !m_useCustomMbr);
		m_statusText->setText(m_useCustomMbr ? tr("isoLX MBR enabled") : tr("isoLX MBR disabled"));
	});
	add({ QKeySequence("Alt+B") }, [this, say] {
		m_detectFakes = !m_detectFakes;
		QSettings().setValue("disableFakeDrivesCheck", !m_detectFakes);
		say(m_detectFakes, lmsg(256, "Fake drive detection"));
	});
	add({ QKeySequence("Ctrl+Alt+Z") }, [this] {
		m_zeroDrive = !m_zeroDrive;
		m_statusText->setText(m_zeroDrive ? tr("The whole drive will be zeroed at the next START") : tr("Drive zeroing disabled"));
	});
}

void MainWindow::showLog()
{
	m_logDialog->show();
	m_logDialog->raise();
	m_logDialog->activateWindow();
}

void MainWindow::showEvent(QShowEvent* e)
{
	QMainWindow::showEvent(e);
	// The style sheet is only fully applied now, which changes some sizes
	QTimer::singleShot(0, this, &MainWindow::fitHeight);
}

// Rows appear and disappear with the options. The window grows and shrinks with them, keeping
// the height the user added, and never gets taller than the screen: the form scrolls instead.
void MainWindow::fitHeight()
{
	const int wanted = sizeHint().height();
	if (wanted == m_fittedHeight)
		return;
	const int extra = qMax(0, height() - m_fittedHeight);
	m_fittedHeight = wanted;
	if (isMaximized() || isFullScreen())
		return;
	const int frame = qMax(frameGeometry().height() - geometry().height(), 40);
	resize(width(), qMin(wanted + extra, screen()->availableGeometry().height() - frame));
}

void MainWindow::checkUpdatesAtStartup()
{
	m_updates->checkAtStartup(this);
}

void MainWindow::showSettings()
{
	if (m_busy)
		return;
	saveSettings();  // the options of this window, which loadSettings() reads again below
	SettingsDialog d(m_updates, this);
	if (d.exec() != QDialog::Accepted)
		return;
	const QString lang = d.save();
	if (d.resetRequested()) {
		logInfo("All settings were deleted");
		m_statusText->setText(tr("All settings were deleted"));
	}
	loadSettings();
	theme::setMode(theme::modeFromString(QSettings().value("theme").toString()));
	updatePartitionAndTarget();
	const QString target = d.resetRequested() && uiLocFile() ? uiLocFile()->match(QLocale::system()) : lang;
	if (!target.isEmpty() && target != uiLanguage() && !m_busy)
		emit languageChangeRequested(target);
}

QString MainWindow::currentImagePath() const
{
	return m_image ? m_image->path : QString();
}

QString MainWindow::currentDevicePath() const
{
	const DeviceInfo* d = currentDevice();
	return d ? d->devPath : QString();
}

void MainWindow::loadSettings()
{
	QSettings s;
	m_listUsbHdd->setChecked(s.value("listUsbHdd", false).toBool());
	m_quick->setChecked(s.value("quickFormat", true).toBool());
	m_verify->setChecked(s.value("verifyWrite", false).toBool());
	m_extLabel->setChecked(s.value("extendedLabel", false).toBool());
	m_oldBiosFixes = s.value("oldBiosFixes", false).toBool();
	m_allowDualUefiBios = s.value("dualUefiBios", false).toBool();
	m_advDriveToggle->setChecked(s.value("advancedDrive", false).toBool());
	m_advFormatToggle->setChecked(s.value("advancedFormat", false).toBool());
	m_lastDir = s.value("lastDir", QDir::homePath()).toString();
	m_useCustomMbr = !s.value("disableCustomMbr", false).toBool();
	m_detectFakes = !s.value("disableFakeDrivesCheck", false).toBool();
	m_validateMd5 = s.value("enableUefiMediaValidation", false).toBool();
	m_expertMode = s.value("expertMode", false).toBool();
	// Saved WUE options only override the ones Rufus persists (UNATTEND_DEFAULT_MASK)
	m_wueMask = UNATTEND_DEFAULT_SELECTION_MASK;
	if (s.contains("wueOptions"))
		m_wueMask = (m_wueMask & ~UNATTEND_DEFAULT_MASK) | (s.value("wueOptions").toInt() & UNATTEND_DEFAULT_MASK);
	m_wueUser = qEnvironmentVariable("USER");
}

void MainWindow::saveSettings()
{
	QSettings s;
	s.setValue("listUsbHdd", m_listUsbHdd->isChecked());
	s.setValue("quickFormat", m_quick->isChecked());
	s.setValue("verifyWrite", m_verify->isChecked());
	s.setValue("extendedLabel", m_extLabel->isChecked());
	s.setValue("oldBiosFixes", m_oldBiosFixes);
	s.setValue("windowWidth", width());
	s.setValue("advancedDrive", m_advDriveToggle->isChecked());
	s.setValue("advancedFormat", m_advFormatToggle->isChecked());
	s.setValue("lastDir", m_lastDir);
}

void MainWindow::setVerbose(bool v)
{
	isolx::setVerbose(v);
}

bool MainWindow::openRequest(const QString& image, const QString& device)
{
	// Never change the image or the drive under a question about them
	if (m_busy || QApplication::activeModalWidget())
		return false;
	preselect(image, device);
	return true;
}

void MainWindow::preselect(const QString& image, const QString& device)
{
	m_preselectDevice = device;
	if (!device.isEmpty())
		refreshDevices();
	if (!image.isEmpty())
		loadImage(image);
}

// ---------------------------------------------------------------------------
// Devices
// ---------------------------------------------------------------------------

void MainWindow::refreshDevices(bool manual)
{
	if (m_busy)
		return;
	EnumerateOptions o;
	o.listUsbHdd = m_listUsbHdd->isChecked();
	int hidden = 0;
	const QList<DeviceInfo> found = enumerateDevices(o, &hidden);
	QStringList keys;
	for (const DeviceInfo& d : found)
		keys << deviceKey(d);
	auto count = [](int n) {
		return n == 1 ? lmsg(208, "%d device found").arg(1) : lmsg(209, "%d devices found").arg(n);
	};
	// Block device events come for many reasons: without a change, the user's choices stay
	const bool changed = keys != m_deviceKeys || hidden != m_hiddenDevices;
	if (!changed && m_preselectDevice.isEmpty()) {
		if (manual)
			m_statusText->setText(count((int)found.size()));
		return;
	}
	const DeviceInfo* cur = currentDevice();
	const QString oldDrive = cur ? driveKey(*cur) : QString();
	const QString wanted = !m_preselectDevice.isEmpty() ? m_preselectDevice : cur ? cur->devPath : QString();
	QStringList oldPaths, newPaths;
	for (const DeviceInfo& d : std::as_const(m_devices))
		oldPaths << d.devPath;
	for (const DeviceInfo& d : found)
		newPaths << d.devPath;
	const bool first = m_hiddenDevices < 0;
	m_devices = found;
	m_deviceKeys = keys;
	m_hiddenDevices = hidden;

	const bool wasUpdating = m_updating;
	m_updating = true;
	m_device->clear();
	for (int i = 0; i < m_devices.size(); i++) {
		const DeviceInfo& d = m_devices[i];
		m_device->addItem(d.displayName(), i);
		m_device->setItemData(i, d.description(), Qt::ToolTipRole);
	}
	int sel = m_devices.isEmpty() ? -1 : 0;
	bool wantedFound = false;
	for (int i = 0; i < m_devices.size(); i++)
		if (m_devices[i].devPath == wanted) {
			sel = i;
			wantedFound = true;
		}
	// Never replace a drive that was asked for by its name (--device) with another one
	const bool notFound = !m_preselectDevice.isEmpty() && !wantedFound;
	if (notFound)
		sel = -1;
	m_device->setCurrentIndex(sel);
	m_device->setPlaceholderText(!m_devices.isEmpty() ? tr("%1 not found: select a drive").arg(m_preselectDevice)
		: hidden ? tr("No USB drive found (%1 hidden)").arg(hidden) : tr("No USB drive found"));
	m_updating = wasUpdating;

	if (notFound) {
		const QString text = tr("%1 was not found, or is not a USB drive").arg(m_preselectDevice);
		logInfo(text);
		m_statusText->setText(text);
	} else if (first || manual || newPaths != oldPaths) {
		m_statusText->setText(count((int)m_devices.size()));
	}
	m_preselectDevice.clear();
	if (changed) {
		logInfo(QStringLiteral("Found %1 device(s)").arg(m_devices.size()));
		if (hidden)
			logInfo(QStringLiteral("%1 hidden: enable 'List USB Hard Drives' to list them").arg(hidden));
		for (const DeviceInfo& d : std::as_const(m_devices))
			logDebug(QStringLiteral("  %1 %2").arg(d.displayName(), d.description()));
	}
	cur = currentDevice();
	if (!first && cur && driveKey(*cur) == oldDrive) {
		updateControlsEnabled();
	} else {
		if (newPaths != oldPaths)
			m_resultShown = false;
		updatePartitionAndTarget();
	}
}

const DeviceInfo* MainWindow::currentDevice() const
{
	const int i = m_device->currentIndex();
	if (i < 0 || i >= m_devices.size())
		return nullptr;
	return &m_devices[i];
}

// ---------------------------------------------------------------------------
// Option logic
// ---------------------------------------------------------------------------

RulesContext MainWindow::rulesContext() const
{
	RulesContext c;
	const DeviceInfo* d = currentDevice();
	c.hasDevice = d != nullptr;
	if (d) {
		c.diskSize = d->size;
		c.sectorSize = d->sectorSize;
		c.currentPtType = d->ptType;
	}
	c.bootType = comboData(m_boot, BT_IMAGE);
	c.image = (c.bootType == BT_IMAGE && m_image) ? m_image.get() : nullptr;
	c.advancedFormat = m_advFormatToggle->isChecked();
	c.allowDualUefiBios = m_allowDualUefiBios;
	c.windowsToGo = windowsToGo();
	c.selectedPartitionScheme = m_selectedPartitionScheme;
	c.availableFsMask = m_fsMask;
	return c;
}

// The choice stays in the list when another image is selected: it only counts where it is offered
bool MainWindow::windowsToGo() const
{
	return comboData(m_imageOption, IMOP_WIN_STANDARD) == IMOP_WIN_TO_GO && comboData(m_boot, BT_IMAGE) == BT_IMAGE &&
		m_image && m_image->hasWinToGo();
}

void MainWindow::updateBootSelection()
{
	// Port of SetBootOptions(). MS-DOS is not offered: it needs Microsoft's diskcopy.dll.
	m_updating = true;
	int current = comboData(m_boot, BT_IMAGE);
	const bool advanced = m_advDriveToggle->isChecked();
	m_boot->clear();
	m_boot->addItem(tr("Non bootable"), BT_NON_BOOTABLE);
	if (m_image)
		m_boot->addItem(QFileInfo(m_image->path).fileName(), BT_IMAGE);
	else
		m_boot->addItem(lmsg(281, "%s (Please select)").arg(lmsg(280, "Disk or ISO image")), BT_IMAGE);
	m_boot->addItem("FreeDOS", BT_FREEDOS);
	if (advanced) {
		m_boot->addItem(QStringLiteral("Syslinux %1").arg(embeddedSyslinux(0).str), BT_SYSLINUX_V4);
		m_boot->addItem(QStringLiteral("Syslinux %1").arg(embeddedSyslinux(1).str), BT_SYSLINUX_V6);
		m_boot->addItem("ReactOS", BT_REACTOS);
		m_boot->addItem(QStringLiteral("Grub %1").arg(kGrub2EmbeddedVersion), BT_GRUB2);
		m_boot->addItem(QStringLiteral("Grub4DOS %1").arg(kGrub4dosVersion), BT_GRUB4DOS);
		m_boot->addItem("UEFI:NTFS", BT_UEFI_NTFS);
	} else if (current >= BT_SYSLINUX_V4) {
		current = BT_IMAGE;
	}
	setComboToData(m_boot, current);
	m_updating = false;
	onBootTypeChanged();
}

void MainWindow::onBootTypeChanged()
{
	const int bt = comboData(m_boot, BT_IMAGE);
	m_selectBtn->setEnabled(!m_busy && bt == BT_IMAGE);
	m_hashBtn->setVisible(bt == BT_IMAGE && m_image != nullptr);
	m_userChangedLabel = false;
	updatePartitionAndTarget();
}

void MainWindow::updatePartitionAndTarget(bool onlyTarget)
{
	const RulesContext c = rulesContext();
	const bool wasUpdating = m_updating;
	m_updating = true;
	if (!onlyTarget) {
		int preferred = -1;
		const auto schemes = allowedPartitionSchemes(c, &preferred);
		m_partition->clear();
		static const char* const names[] = { "MBR", "GPT", "Super Floppy Disk" };
		for (int s : schemes)
			m_partition->addItem(names[s], s);
		setComboToData(m_partition, preferred);
	}
	const int pt = comboData(m_partition, PS_MBR);
	m_target->clear();
	for (const TargetEntry& t : allowedTargetSystems(c, pt))
		m_target->addItem(t.label, QVariant::fromValue(t.target | (t.dual ? 0x100 : 0)));
	m_target->setCurrentIndex(m_target->count() ? 0 : -1);
	m_updating = wasUpdating;
	m_imageOptionRow->setVisible(c.image && c.image->hasWinToGo());
	if (!onlyTarget)
		updatePersistence();
	updateFileSystems();
}

void MainWindow::updateFileSystems()
{
	RulesContext c = rulesContext();
	const int target = comboData(m_target, TT_BIOS) & 0xFF;
	int defaultFs = FS_UNKNOWN;
	const auto list = allowedFileSystems(c, target, &defaultFs);
	const bool wasUpdating = m_updating;
	m_updating = true;
	m_fs->clear();
	for (int fs : list) {
		QString name = fsName(fs);
		if (fs == FS_FAT32 && c.diskSize > LARGE_FAT32_SIZE)
			name = "Large FAT32";
		if (fs == defaultFs)
			name = lmsg(30, "%s (Default)").arg(name);
		m_fs->addItem(name, fs);
	}
	// Re-select the user's last FS, else the one that suits the image, else the default
	int want = m_selectedFs;
	if (c.image) {
		const int pref = preferredFsForImage(c, target, list);
		if (pref != FS_UNKNOWN)
			want = pref;
	}
	if (m_fs->findData(want) < 0)
		want = defaultFs;
	setComboToData(m_fs, want);
	m_updating = wasUpdating;
	updateClusterSizes();
	updateLabel();
	updateLabelHint();
	updateControlsEnabled();
}

void MainWindow::updateClusterSizes()
{
	const RulesContext c = rulesContext();
	const int fs = comboData(m_fs, FS_UNKNOWN);
	m_cluster->clear();
	if (fs < 0)
		return;
	const auto cs = clusterSizes(c);
	int def = 0;
	const auto sizes = clusterSizeList(cs[fs], &def);
	for (int i = 0; i < (int)sizes.size(); i++) {
		QString t = sizes[i] ? clusterLabel(sizes[i]) : tr("Default");
		if (i == def && sizes[i])
			t = lmsg(30, "%s (Default)").arg(t);
		m_cluster->addItem(t, sizes[i]);
	}
	m_cluster->setCurrentIndex(def);
}

void MainWindow::updateLabel()
{
	// Port of SetProposedLabel(): image label, else the drive's label, else its size ("32GB")
	if (m_userChangedLabel)
		return;
	const DeviceInfo* d = currentDevice();
	const int bt = comboData(m_boot, BT_IMAGE);
	const int fs = comboData(m_fs, FS_FAT32);
	QString label;
	if (bt == BT_IMAGE && m_image && !m_image->label.isEmpty())
		label = m_image->label;
	else if (d)
		label = d->label;
	label = toValidLabel(label, fs);
	if (label.isEmpty() && d)
		label = sizeLabel(d->size);
	m_label->setText(label);
	updateLabelHint();
}

// File systems limit the length and the characters of a label: show what will be written
void MainWindow::updateLabelHint()
{
	const QString typed = m_label->text(), valid = toValidLabel(typed, comboData(m_fs, FS_FAT32));
	const bool differs = m_label->isEnabled() && currentDevice() && !typed.trimmed().isEmpty() && valid != typed;
	m_labelHint->setText(valid.isEmpty() ? tr("This label can't be used on this file system")
	                                     : tr("Will be written as: %1").arg(valid));
	m_labelHint->setVisible(differs);
}

void MainWindow::updateReadiness()
{
	const DeviceInfo* d = currentDevice();
	const bool imageMissing = comboData(m_boot, BT_IMAGE) == BT_IMAGE && !m_image;
	QString missing;
	if (!d && !m_devices.isEmpty())
		missing = tr("Select a drive");
	else if (!d)
		missing = m_hiddenDevices > 0 ? tr("Connect a USB drive, or list the USB hard drives") : tr("Connect a USB drive");
	else if (d->readOnly)
		missing = tr("This drive is write protected");
	else if (imageMissing)
		missing = tr("Select a disk or ISO image");
	const bool scanning = m_scanWatcher.isRunning();
	m_start->setEnabled(missing.isEmpty() && !scanning);
	m_start->setToolTip(missing);
	if (!scanning && !m_resultShown)
		setProgressText(missing.isEmpty() ? tr("READY") : missing, 0);
}

void MainWindow::updateControlsEnabled()
{
	if (m_busy)
		return;
	const bool hasDevice = currentDevice() != nullptr;
	const int bt = comboData(m_boot, BT_IMAGE);
	const bool ddOnly = bt == BT_IMAGE && m_image && m_image->isDDOnly();
	for (QWidget* w : { static_cast<QWidget*>(m_partition), static_cast<QWidget*>(m_target),
	                    static_cast<QWidget*>(m_fs), static_cast<QWidget*>(m_cluster),
	                    static_cast<QWidget*>(m_label), static_cast<QWidget*>(m_quick) })
		w->setEnabled(hasDevice && !ddOnly);
	m_verify->setEnabled(bt == BT_IMAGE && !windowsToGo());
	const bool oldBios = hasDevice && oldBiosFixesApplicable(rulesContext(), comboData(m_partition, PS_MBR),
		comboData(m_target, TT_BIOS) & 0xFF);
	m_oldBios->setEnabled(oldBios);
	m_oldBios->setChecked(oldBios && m_oldBiosFixes);
	m_extLabel->setEnabled(hasDevice && !ddOnly && !isExt(comboData(m_fs, FS_FAT32)));
	m_hashBtn->setEnabled(m_image != nullptr);
	m_saveBtn->setEnabled(hasDevice);
	updateUefiValidation();
	updateLabelHint();
	updateReadiness();
}

// The largest persistence partition: the drive minus 110% of the image's projected size
uint64_t MainWindow::persistenceMax() const
{
	const DeviceInfo* d = currentDevice();
	if (!d || !m_image)
		return 0;
	const uint64_t reserved = m_image->projectedSize * 110 / 100;
	return d->size > reserved ? d->size - reserved : 0;
}

bool MainWindow::persistenceActive() const
{
	return comboData(m_boot, BT_IMAGE) == BT_IMAGE && m_image && m_image->isIso && m_image->hasPersistence();
}

// SetPersistencePos(): "0 (No persistence)" disables the size field and the units
void MainWindow::setPersistencePos(uint64_t pos)
{
	const bool on = comboData(m_boot, BT_IMAGE) == BT_IMAGE && pos != 0;
	m_persistSize->setText(on ? QString::number(pos) : QStringLiteral("0 (%1)").arg(lmsg(124, "No persistence")));
	m_persistSize->setEnabled(on);
	m_persistUnits->setEnabled(on);
	m_persistUnits->setVisible(on);
}

// ToggleImageOptions() + SetPersistenceSize()
void MainWindow::updatePersistence()
{
	const bool show = persistenceActive();
	m_persistRow->setVisible(show);
	if (!show)
		return;
	const DeviceInfo* d = currentDevice();
	uint64_t max = 0, pos = 0;
	const bool wasUpdating = m_updating;
	m_updating = true;
	if (d) {
		const PersistenceScale ps = persistenceScale(d->size, m_image->projectedSize, m_persistenceSize, m_persistUnit);
		static const char* const units[] = { "MB", "GB", "TB" };
		m_persistUnits->clear();
		for (int i = 0; i < ps.units; i++)
			m_persistUnits->addItem(tr(units[i]), i);
		m_persistenceSize = ps.size;
		m_persistUnit = ps.unit;
		m_persistUnits->setCurrentIndex(m_persistUnit);
		max = ps.max;
		pos = ps.pos;
	}
	m_persistSlider->setRange(0, (int)std::min<uint64_t>(max, INT_MAX));
	m_persistSlider->setValue((int)pos);
	m_updating = wasUpdating;
	setPersistencePos(pos);
}

// EnableUefiValidation(): only for ISO mode, UEFI bootable images
void MainWindow::updateUefiValidation()
{
	const int bt = comboData(m_boot, BT_IMAGE);
	const int target = comboData(m_target, TT_BIOS);
	bool enable = bt == BT_IMAGE && m_image && m_image->isEfiBootable() && !m_image->isDDOnly();
	if (enable && (target & 0xFF) == TT_BIOS && !(target & 0x100) && m_image->hasWindows() && !m_allowDualUefiBios)
		enable = false;
	if (windowsToGo())
		enable = false;
	const QSignalBlocker b(m_uefiValidation);
	m_uefiValidation->setChecked(enable && m_validateMd5);
	m_uefiValidation->setEnabled(enable && !m_busy);
}

// What Rufus checks before it starts to create a Windows To Go drive
bool MainWindow::checkWindowsToGo(const ImageReport& img, const DeviceInfo& d, Job* job)
{
	if (job->fs != FS_NTFS) {
		QMessageBox::critical(this, lmsg(92, "Unsupported filesystem"),
			lmsg(97, "'%s' can only be applied if the file system is NTFS.").arg(lmsg(118, "Windows To Go")));
		return false;
	}
	if (findTool("wimlib-imagex").isEmpty()) {
		QMessageBox::critical(this, tr("Missing tool"),
			tr("isoLX creates Windows To Go drives with 'wimlib-imagex': install the 'wimtools' (Debian, Ubuntu) or "
			   "'wimlib' (Fedora, Arch) package."));
		return false;
	}
	if (img.wimImages.isEmpty()) {
		showError(tr("Error"), tr("The Windows editions of this image could not be read"));
		return false;
	}
	// Windows only starts from removable drives since version 1703
	if (d.removable && img.winVersion.build < 15000 &&
	    QMessageBox::warning(this, lmsg(190, "Incompatible drive detected"),
			lmsg(98, "IMPORTANT: You are trying to install 'Windows To Go', but your target drive doesn't have the 'FIXED' "
			         "attribute. Because of this Windows will most likely freeze during boot, as Microsoft hasn't designed it to "
			         "work with drives that instead have the 'REMOVABLE' attribute.\n\nDo you still want to proceed?"),
			QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
		return false;
	return true;
}

// The "Windows User Experience" dialog (BootCheck). Returns false if the user cancelled.
bool MainWindow::askWindowsOptions(const ImageReport& img, Job* job)
{
	if (windowsToGo()) {
		// The only edition, or the one that is chosen below
		job->winToGoIndex = img.wimImages.first().index;
		if (!img.isWindows1x()) {
			// Rufus only customizes Windows 10 and 11
			QStringList editions;
			for (const WimImage& im : img.wimImages)
				editions << im.label();
			bool ok = true;
			const QString e = editions.size() < 2 ? editions.first() : QInputDialog::getItem(this, lmsg(291, "Version selection"),
				lmsg(292, "Please select the version of Windows you want to install:"), editions, 0, false, &ok);
			job->winToGoIndex = img.wimImages[std::max<qsizetype>(0, editions.indexOf(e))].index;
			return ok;
		}
	} else if (!img.isWindows1x()) {
		return true;
	}
	if (img.hasPantherUnattend && !windowsToGo()) {
		logInfo("NOTICE: A '/sources/$OEM$/$$/Panther/unattend.xml' was detected on the ISO.");
		logInfo("As a result, the 'Windows User Experience dialog' will not be displayed.");
		return true;
	}
	const bool toGo = windowsToGo();
	WueDialog d(img, toGo, m_wueMask, m_expertMode, m_wueUser, m_wueEditionRow, this);
	if (d.exec() != QDialog::Accepted)
		return false;
	int flags = d.flags();
	m_wueUser = d.username();
	m_wueEditionRow = d.editionRow();
	// Remember the choices for the options that were offered (Rufus SETTING_WUE_OPTIONS)
	m_wueMask = (m_wueMask & ~d.offeredMask()) | flags;
	QSettings().setValue("wueOptions", m_wueMask & UNATTEND_DEFAULT_MASK);

	if (toGo) {
		job->winToGoIndex = d.editionIndex();
		if (flags)
			flags |= UNATTEND_WINDOWS_TO_GO;
	}
	UnattendOptions o;
	o.flags = flags;
	o.arch = unattendArch(img);
	o.editionIndex = d.editionIndex();
	o.username = d.username();
	o.setupLanguage = img.bootWimLanguage.isEmpty() ? QStringLiteral("en-US") : img.bootWimLanguage;
	o.regional = hostRegionalSettings();
	QStringList log;
	const QByteArray xml = createUnattendXml(o, &log);
	for (const QString& l : log)
		logInfo(l);
	if (xml.isEmpty())
		return true;
	job->unattendFlags = flags;
	job->unattendXml = QString::fromUtf8(xml);
	// Fully unattended media are marked as such
	if ((flags & UNATTEND_SILENT_INSTALL) && !job->label.contains(" (SILENT)"))
		job->label += " (SILENT)";
	return true;
}

// ---------------------------------------------------------------------------
// Image selection and scanning
// ---------------------------------------------------------------------------

void MainWindow::selectImage()
{
	const QString path = QFileDialog::getOpenFileName(this, tr("Select an image"), m_lastDir, tr(kImageFilter));
	if (!path.isEmpty())
		loadImage(path);
}

void MainWindow::loadImage(const QString& path)
{
	if (m_busy)
		return;
	if (m_scanWatcher.isRunning()) {
		// The last choice wins
		m_nextImage = path;
		m_scanCancel = true;
		return;
	}
	m_resultShown = false;
	m_lastDir = QFileInfo(path).absolutePath();
	logInfo(QStringLiteral("Image: %1").arg(path));
	m_statusText->setText(lmsg(202, "Scanning image..."));
	setProgressText(lmsg(202, "Scanning image..."), -1);
	m_progress->setRange(0, 0);  // busy indicator
	m_start->setEnabled(false);
	m_scanCancel = false;
	m_scanWatcher.setFuture(QtConcurrent::run([this, path]() {
		ScanResult r;
		r.ok = scanImage(path, &r.report, &r.error, &m_scanCancel);
		return r;
	}));
}

void MainWindow::onScanFinished()
{
	m_progress->setRange(0, 1000);
	const ScanResult r = m_scanWatcher.result();
	if (!m_nextImage.isEmpty()) {
		const QString next = m_nextImage;
		m_nextImage.clear();
		loadImage(next);
		return;
	}
	if (!r.ok) {
		m_statusText->setText(lmsg(203, "Failed to scan image"));
		logInfo(r.error);
		updateControlsEnabled();
		QMessageBox::warning(this, tr("Unsupported image"), r.error);
		return;
	}
	m_image = std::make_unique<ImageReport>(r.report);
	{
		const QSignalBlocker b(m_imageOption);
		m_imageOption->setCurrentIndex(0);
	}
	m_selectedFs = FS_UNKNOWN;
	m_userChangedLabel = false;
	m_statusText->setText(tr("Using image: %1").arg(QFileInfo(m_image->path).fileName()));
	m_updating = true;
	setComboToData(m_boot, BT_IMAGE);
	m_updating = false;
	updateBootSelection();
	if (m_image->missingBytes) {
		// Rufus: a download that was interrupted is the most common cause of a drive that doesn't boot
		QMessageBox::warning(this, lmsg(297, "Truncated ISO detected"),
			lmsg(298, "The ISO file you have selected does not match its declared size: %s of data is missing!\n\nIf you "
			          "obtained this file from the Internet, you should try to download a new copy and verify that the MD5 "
			          "or SHA checksums match the official ones.").arg(formatSize(m_image->missingBytes)));
	} else if (m_image->noBootMarker) {
		QMessageBox::warning(this, tr("Image"), tr("This compressed file does not start like a disk image: it has no "
			"partition table. If it is an archive, or a compressed ISO, extract it first and select the file it contains."));
	} else if (m_image->isIso && !m_image->isEfiBootable() && !m_image->isBiosBootable() && !m_image->isDDBootable()) {
		QMessageBox::information(this, tr("Image"), tr("This ISO image does not appear to be bootable. "
			"Its files will be copied to the drive, but the drive may not boot."));
	}
}

void MainWindow::showHashes()
{
	if (!m_image)
		return;
	auto* d = new HashDialog(m_image->path, this);
	d->setAttribute(Qt::WA_DeleteOnClose);
	d->show();
}

// The only file in a drop or in the clipboard, empty when there is none
static QString singleFile(const QMimeData* m)
{
	const QList<QUrl> urls = m ? m->urls() : QList<QUrl>();
	QString path = urls.size() == 1 ? urls.first().toLocalFile() : QString();
	if (urls.isEmpty() && m && m->hasText()) {
		const QString text = m->text().trimmed();
		if (text.startsWith('/') && !text.contains('\n'))
			path = text;
	}
	return QFileInfo(path).isFile() ? path : QString();
}

void MainWindow::pasteImage()
{
	const QString path = singleFile(QGuiApplication::clipboard()->mimeData());
	if (path.isEmpty())
		m_statusText->setText(tr("The clipboard does not hold an image file"));
	else
		loadImage(path);
}

void MainWindow::dragEnterEvent(QDragEnterEvent* e)
{
	if (!m_busy && !singleFile(e->mimeData()).isEmpty())
		e->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* e)
{
	const QString path = singleFile(e->mimeData());
	if (path.isEmpty())
		return;
	e->acceptProposedAction();
	loadImage(path);
}

// ---------------------------------------------------------------------------
// Operation
// ---------------------------------------------------------------------------

bool MainWindow::askWriteMode(bool* ddMode)
{
	// Rufus's "ISOHybrid image detected" dialog
	QDialog dlg(this);
	dlg.setWindowTitle(lmsg(274, "%s image detected").arg("ISOHybrid"));
	auto* lay = new QVBoxLayout(&dlg);
	const QString isoImage = lmsg(36, "ISO Image"), ddImage = lmsg(95, "DD Image");
	auto* text = new QLabel(lmsg(275, "The image you have selected is an 'ISOHybrid' image. This means it can be written "
		"either in %s (file copy) mode or %s (disk image) mode.\n"
		"Rufus recommends using %s mode, so that you always have full access to the drive after writing it.\n"
		"However, if you encounter issues during boot, you can try writing this image again in %s mode.\n\n"
		"Please select the mode that you want to use to write this image:").arg(isoImage, ddImage, isoImage, ddImage));
	text->setWordWrap(true);
	auto* iso = new QRadioButton(lmsg(276, "Write in %s mode (Recommended)").arg(isoImage));
	auto* dd = new QRadioButton(lmsg(277, "Write in %s mode").arg(ddImage));
	iso->setChecked(true);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
	connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
	lay->addWidget(text);
	lay->addWidget(iso);
	lay->addWidget(dd);
	lay->addWidget(buttons);
	dlg.resize(520, dlg.sizeHint().height());
	if (dlg.exec() != QDialog::Accepted)
		return false;
	*ddMode = dd->isChecked();
	return true;
}

bool MainWindow::getBootFiles(const Job& job, Job* out)
{
	const BootFilesPlan plan = planBootFiles(job.bootType, m_image.get(), job.partitionScheme, job.targetSystem);
	if (plan.files.empty())
		return true;
	auto apply = [out](const BootFileNeed& f, const QString& path) {
		switch (f.kind) {
		case BootFileNeed::Kind::SyslinuxSys: out->ldlinuxSys = path; break;
		case BootFileNeed::Kind::SyslinuxBss: out->ldlinuxBss = path; break;
		case BootFileNeed::Kind::SyslinuxC32: out->ldlinuxC32 = path; break;
		case BootFileNeed::Kind::Grub2Core: out->grub2Core = path; break;
		case BootFileNeed::Kind::Grub4dosGrldr: out->grldr = path; break;
		}
	};
	bool allCached = true;
	for (const auto& f : plan.files)
		allCached = allCached && !f.cachedPath.isEmpty();
	if (allCached) {
		for (const auto& f : plan.files)
			apply(f, f.cachedPath);
		return true;
	}

	// Ask, as Rufus does (Yes / No [/ Cancel])
	QMessageBox::StandardButtons buttons = QMessageBox::Yes | QMessageBox::No;
	if (plan.allowCancel)
		buttons |= QMessageBox::Cancel;
	const auto answer = QMessageBox::warning(this, plan.title, plan.question, buttons, QMessageBox::Yes);
	if (answer == QMessageBox::Cancel)
		return false;
	if (answer != QMessageBox::Yes) {
		switch (plan.onDecline) {
		case BootFilesPlan::OnDecline::Abort:
			return false;
		case BootFilesPlan::OnDecline::UseEmbedded:
			logInfo("Will use the boot files that come with isoLX");
			return true;
		case BootFilesPlan::OnDecline::Continue:
			return true;
		}
	}

	std::vector<std::pair<const BootFileNeed*, QString>> got;
	for (const auto& f : plan.files) {
		if (!f.cachedPath.isEmpty()) {
			got.push_back({ &f, f.cachedPath });
			continue;
		}
		QString path, err;
		bool notFound = false;
		m_statusText->setText(lmsg(85, "Downloading %s").arg(f.name));
		if (!downloadBootFile(this, f, &path, &err, &notFound)) {
			m_statusText->setText(lmsg(242, "Failed to download file."));
			logInfo(QStringLiteral("Download of %1 failed: %2").arg(f.name, err));
			if (err == tr("Download cancelled"))
				return false;
			if (plan.failIsFatal) {
				QMessageBox::critical(this, tr("Download failed"),
					tr("Could not download '%1': %2\n\nThe operation was cancelled.").arg(f.name, err));
				return false;
			}
			logInfo(plan.failNote);
			// Mixed downloaded and embedded Syslinux files would not work: use the embedded ones
			return true;
		}
		got.push_back({ &f, path });
	}
	for (const auto& g : got)
		apply(*g.first, g.second);
	m_statusText->setText(tr("Download complete"));
	return true;
}

// The image may have been moved, replaced or changed since it was scanned
bool MainWindow::imageStillValid(const DeviceInfo& d)
{
	const QFileInfo fi(m_image->path);
	if (!fi.isFile() || !fi.isReadable()) {
		showError(tr("Image"), lmsg(322, "Unable to open or read '%s'").arg(m_image->path));
		return false;
	}
	if ((uint64_t)fi.size() != m_image->imageSize) {
		m_statusText->setText(tr("The image has changed: it was read again"));
		loadImage(m_image->path);
		return false;
	}
	if (disksOfFile(m_image->path).contains(d.name)) {
		showError(lmsg(358, "Unsupported image location"),
			lmsg(359, "You cannot use an image that is located on the target drive, since that drive is going to be "
			          "completely erased. Please move the image to a different location and try again."));
		return false;
	}
	return true;
}

// Rufus's last warning, with what is about to be lost: a letter of difference in a device
// name is easy to miss, a familiar partition is not
bool MainWindow::confirmErase(const DeviceInfo d, const Job& job)
{
	QStringList lines;
	lines << tr("Drive: %1").arg(QStringLiteral("%1, %2, %3").arg(d.description(), d.devPath, formatSize(d.size, true)));
	constexpr int kMaxPartitions = 5;
	for (int i = 0; i < d.partitions.size() && i < kMaxPartitions; i++)
		lines << QStringLiteral("    ") + partitionText(d.partitions[i]);
	if (d.partitions.size() > kMaxPartitions)
		lines << QStringLiteral("    ") + tr("and %1 more").arg(d.partitions.size() - kMaxPartitions);
	if (job.bootType == BT_IMAGE)
		lines << tr("Image: %1").arg(QStringLiteral("%1 (%2)").arg(QFileInfo(job.imagePath).fileName(),
			job.mode == Job::Mode::DDImage ? lmsg(95, "DD Image") : lmsg(36, "ISO Image")));
	if (job.zeroDrive)
		lines << tr("The whole drive will be zeroed first, which can take hours");
	if (job.checkBadBlocks)
		lines << tr("The whole drive will be checked for bad blocks first, which can take hours");

	QMessageBox box(QMessageBox::Warning, tr("isoLX"), QString(), QMessageBox::Ok | QMessageBox::Cancel, this);
	box.setTextFormat(Qt::PlainText);
	box.setText(tr("WARNING: ALL DATA ON DEVICE '%1' WILL BE DESTROYED.\n"
		"To continue with this operation, click OK. To quit click CANCEL.").arg(d.displayName()));
	// Labels come from the drive: never read them as HTML
	QString details = lines.join('\n').toHtmlEscaped();
	details.replace("    ", "&nbsp;&nbsp;&nbsp;&nbsp;").replace('\n', "<br>");
	box.setInformativeText(details);
	box.setDefaultButton(QMessageBox::Cancel);
	return box.exec() == QMessageBox::Ok;
}

void MainWindow::showError(const QString& title, const QString& text)
{
	QMessageBox box(QMessageBox::Critical, title, text, QMessageBox::Close, this);
	box.setTextFormat(Qt::PlainText);
	const QAbstractButton* log = box.addButton(tr("Show the log"), QMessageBox::ActionRole);
	box.setDefaultButton(QMessageBox::Close);
	box.setEscapeButton(QMessageBox::Close);
	box.exec();
	if (box.clickedButton() == log)
		showLog();
}

void MainWindow::onStart()
{
	if (!currentDevice() || m_busy)
		return;
	// A copy: the list can change while a dialog is open
	const DeviceInfo dev = *currentDevice();
	const DeviceInfo* d = &dev;
	const RulesContext c = rulesContext();
	Job job;
	job.device = d->devPath;
	job.expectedSize = d->size;
	job.bootType = c.bootType;
	job.partitionScheme = comboData(m_partition, PS_MBR);
	const int target = comboData(m_target, TT_BIOS);
	job.targetSystem = target & 0xFF;
	job.dualBiosUefi = (target & 0x100) != 0;
	job.fs = comboData(m_fs, FS_FAT32);
	job.clusterSize = (uint32_t)m_cluster->currentData().toUInt();
	job.label = m_label->text();
	job.quickFormat = m_quick->isChecked();
	job.zeroDrive = m_zeroDrive;
	job.verbose = isolx::verbose();

	if (c.bootType == BT_IMAGE) {
		if (!m_image || !imageStillValid(*d))
			return;
		job.imagePath = m_image->path;
		job.verifyWrite = m_verify->isChecked();
		bool dd = m_image->isDDOnly() || m_image->isCompressed || m_image->isVhd;
		// Persistence means ISO mode: the ISO/DD question is only asked without it
		const uint64_t persistence = persistenceActive() && !dd ? m_persistenceSize : 0;
		if (!dd && m_image->isIso && m_image->isDDBootable() && persistence == 0) {
			if (!askWriteMode(&dd))
				return;
		}
		if (dd) {
			job.mode = Job::Mode::DDImage;
			job.compression = m_image->compression;
			// A VHD/VHDX holds a disk of projectedSize bytes; a compressed image's size is checked while writing
			const uint64_t need = m_image->isVhd ? m_image->projectedSize : m_image->imageSize;
			if (!m_image->isCompressed && need > d->size) {
				QMessageBox::critical(this, lmsg(88, "Image is too big"), lmsg(89, "The image is too big for the selected target."));
				return;
			}
		} else {
			job.mode = Job::Mode::IsoExtract;
			if (m_image->projectedSize > d->size) {
				QMessageBox::critical(this, lmsg(88, "Image is too big"), lmsg(89, "The image is too big for the selected target."));
				return;
			}
			// BootCheck(): file system / target compatibility
			const ImageReport& ir = *m_image;
			if (job.targetSystem == TT_UEFI && !job.dualBiosUefi && !ir.isEfiBootable()) {
				QMessageBox::critical(this, tr("Unsupported ISO"),
					tr("When using UEFI Target Type, only EFI bootable ISO images are supported. "
					   "Please select an EFI bootable ISO or set the Target Type to BIOS."));
				return;
			}
			if (job.targetSystem == TT_BIOS &&
			    ((job.fs == FS_NTFS && !ir.hasWindows() && !ir.hasGrub() && (!ir.hasSyslinux() || (ir.slVersion >> 8) <= 5)) ||
			     (isFat(job.fs) && !ir.hasSyslinux() && !m_allowDualUefiBios && !ir.isEfiBootable() && !ir.hasReactOS() &&
			      !ir.hasKolibriOS() && !ir.hasGrub()) ||
			     (isFat(job.fs) && (ir.hasWindows() || ir.hasWininst()) && !m_allowDualUefiBios && !job.dualBiosUefi))) {
				QMessageBox::critical(this, tr("Unsupported filesystem"),
					tr("The file system currently selected can not be used with this type of ISO. "
					   "Please select a different file system or use a different ISO."));
				return;
			}
			if (job.fs == FS_FAT16 && ir.hasKolibriOS()) {
				QMessageBox::critical(this, lmsg(92, "Unsupported filesystem"), lmsg(189, "This ISO image is not compatible with the selected filesystem"));
				return;
			}
			if (isFat(job.fs) && m_image->has4GBFile && m_image->has4GBFile != 0x11) {
				QMessageBox::critical(this, lmsg(92, "Unsupported filesystem"),
					lmsg(100, "This ISO image contains a file larger than 4 GB, which is more than the maximum size "
					          "allowed for a FAT or FAT32 file system."));
				return;
			}
			// A >4GB install.wim is split into install.swm parts for FAT32
			if (isFat(job.fs) && m_image->has4GBFile == 0x11 && findTool("wimlib-imagex").isEmpty()) {
				QMessageBox::critical(this, tr("Missing tool"),
					tr("This image has an install.wim larger than 4 GB, which must be split for FAT32. isoLX uses "
					   "'wimlib-imagex' for this: install the 'wimtools' (Debian, Ubuntu) or 'wimlib' (Fedora, Arch) "
					   "package, or select NTFS."));
				return;
			}
			job.validateMd5 = m_uefiValidation->isEnabled() && m_uefiValidation->isChecked();
			if (windowsToGo() && !checkWindowsToGo(ir, *d, &job))
				return;
			if (!askWindowsOptions(ir, &job))
				return;
			const int wimFlags = UNATTEND_WINPE_SETUP_MASK | UNATTEND_USE_MS2023_BOOTLOADERS;
			if (!job.winToGoIndex && (job.unattendFlags & wimFlags) && findTool("wimlib-imagex").isEmpty()) {
				QMessageBox::critical(this, tr("Missing tool"),
					tr("The selected Windows options need to modify boot.wim, which isoLX does with 'wimlib-imagex': "
					   "install the 'wimtools' (Debian, Ubuntu) or 'wimlib' (Fedora, Arch) package."));
				return;
			}
		}
		job.extraPartitions = extraPartitions(c, job.fs, job.targetSystem, dd, dd ? 0 : persistence);
		if (job.extraPartitions & XP_PERSISTENCE) {
			if (job.partitionScheme == PS_SFD) {
				QMessageBox::critical(this, lmsg(123, "Persistent partition size"), tr("A persistent partition needs a partition table (MBR or GPT)."));
				return;
			}
			job.persistenceSize = persistence;
		}
	} else {
		job.mode = Job::Mode::Format;
		job.extraPartitions = extraPartitions(c, job.fs, job.targetSystem, false, 0);
		if (c.bootType == BT_UEFI_NTFS && job.fs != FS_NTFS && job.fs != FS_EXFAT) {
			QMessageBox::critical(this, tr("Incompatible file system"),
				tr("UEFI:NTFS requires an NTFS or exFAT file system."));
			return;
		}
		if (c.bootType == BT_FREEDOS) {
			const DosLocale loc = detectDosLocale();
			job.dosKeyboard = loc.keyboard;
			job.dosCodepage = loc.codepage;
		}
	}
	job.extendedLabel = job.mode != Job::Mode::DDImage && m_extLabel->isChecked() && !isExt(job.fs);
	job.oldBiosFixes = job.mode != Job::Mode::DDImage && m_oldBios->isEnabled() && m_oldBios->isChecked();
	job.ejectWhenDone = QSettings().value("ejectWhenDone", false).toBool();
	if (job.winToGoIndex)
		job.verifyWrite = false;
	job.allowDualUefiBios = m_allowDualUefiBios;
	job.useCustomMbr = m_useCustomMbr;
	job.checkBadBlocks = m_badBlocks->isChecked();
	job.badBlocksType = std::max(0, m_passes->currentIndex());
	job.detectFakes = m_detectFakes;
	if (job.mode != Job::Mode::DDImage && !getBootFiles(job, &job))
		return;

	// Dialogs were open: the drive may be gone, or be another one
	auto unchanged = [this, d] {
		refreshDevices();
		const DeviceInfo* now = currentDevice();
		if (now && now->devPath == d->devPath && now->size == d->size && now->serial == d->serial)
			return true;
		showError(tr("Error"), tr("The drive %1 has changed or was removed. Select the drive again.").arg(d->devPath));
		return false;
	};
	if (!unchanged() || !confirmErase(*currentDevice(), job) || !unchanged())
		return;

	logInfo(QStringLiteral("\nFormat operation started"));
	m_jobMode = job.mode;
	m_jobVerify = job.verifyWrite;
	m_jobTarget = QStringLiteral("%1 (%2)").arg(d->description(), d->devPath);
	QString err;
	setBusy(true);
	if (!m_runner->start(job, &err)) {
		setBusy(false);
		showError(tr("Error"), err);
		return;
	}
	m_zeroDrive = false;
}

void MainWindow::onSaveImage()
{
	if (!currentDevice() || m_busy)
		return;
	// A copy: the list can change while a dialog is open
	const DeviceInfo dev = *currentDevice();
	const DeviceInfo* d = &dev;
	// Port of SaveImage(). Formats: VHDX (Rufus's default), fixed VHD, raw.
	// FFU and ISO need Windows' dism/oscdimg and are not offered.
	const QString fVhdx = tr("VHDX Image (*.vhdx)"), fVhd = tr("VHD Image (*.vhd)"), fImg = tr("Raw disk image (*.img)");
	QSettings settings;
	const QString pref = settings.value("saveImageType", "vhdx").toString();
	QString filter = pref == "vhd" ? fVhd : pref == "img" ? fImg : fVhdx;
	QString base = d->label.isEmpty() ? d->name : d->label;
	base.replace(QRegularExpression("[/\\\\:*?\"<>|]"), "_");
	QString path = QFileDialog::getSaveFileName(this, tr("Save the drive to an image"),
		m_lastDir + "/" + base + "." + pref, QStringList{ fVhdx, fVhd, fImg }.join(";;"), &filter);
	if (path.isEmpty())
		return;
	// From the extension, checking .vhdx before .vhd
	QString format;
	if (path.endsWith(".vhdx", Qt::CaseInsensitive)) format = "vhdx";
	else if (path.endsWith(".vhd", Qt::CaseInsensitive)) format = "vhd";
	else if (path.endsWith(".img", Qt::CaseInsensitive) || path.endsWith(".raw", Qt::CaseInsensitive) ||
	         path.endsWith(".bin", Qt::CaseInsensitive)) format = "img";
	else {
		format = filter == fVhd ? "vhd" : filter == fImg ? "img" : "vhdx";
		path += "." + format;
	}
	settings.setValue("saveImageType", format);
	m_lastDir = QFileInfo(path).absolutePath();
	path = QFileInfo(path).absoluteFilePath();
	if (disksOfFile(QFileInfo(path).absolutePath()).contains(d->name)) {
		showError(tr("Save the drive to an image"), tr("The image can't be saved on the drive that is being saved."));
		return;
	}

	const QStorageInfo storage(QFileInfo(path).absolutePath());
	if (storage.isValid() && (uint64_t)storage.bytesAvailable() < d->size + 512) {
		if (QMessageBox::warning(this, tr("Not enough space"),
			tr("There may not be enough free space for this image: %1 are needed, %2 are available.\n"
			   "Areas of the drive that only hold zeros are not stored, so it can still fit. Continue?")
				.arg(formatSize(d->size + 512), formatSize((uint64_t)storage.bytesAvailable())),
			QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
			return;
	}

	Job job;
	job.mode = Job::Mode::SaveImage;
	job.device = d->devPath;
	job.expectedSize = d->size;
	// Written beside the image and renamed when it is complete: an existing image is only
	// replaced by one that is good
	m_savePart = path + ".isolx-part";
	job.imagePath = m_savePart;
	job.saveFormat = format;
	job.bootType = BT_NON_BOOTABLE;
	job.verbose = isolx::verbose();
	logInfo(QStringLiteral("\nSave to image operation started"));
	m_jobMode = job.mode;
	m_jobVerify = false;
	m_jobTarget = QFileInfo(path).fileName();
	m_savePath = path;
	QString err;
	setBusy(true);
	if (!m_runner->start(job, &err)) {
		setBusy(false);
		m_savePath.clear();
		showError(tr("Error"), err);
	}
}

void MainWindow::onHelperQuestion(const QString& id, const QString& title, const QString& text,
                                  const QStringList& buttons, const QString& details)
{
	if (id == "badblocks") {
		// Rufus keeps a report and asks Abort / Retry / Ignore
		QString reportPath = stateDir() + QStringLiteral("/badblocks-%1.log")
			.arg(QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss"));
		QDir().mkpath(stateDir());
		QFile f(reportPath);
		if (!f.open(QIODevice::WriteOnly) || f.write(details.toUtf8()) < 0 || !f.flush())
			reportPath = tr("(the report could not be saved)");
		logInfo(details);
		QMessageBox box(QMessageBox::Warning, tr("Bad blocks found"),
			tr("%1\nA more detailed report can be found in:\n%2").arg(text, reportPath), QMessageBox::NoButton, this);
		box.addButton(QMessageBox::Abort);
		box.addButton(QMessageBox::Retry);
		box.addButton(QMessageBox::Ignore);
		box.setDefaultButton(QMessageBox::Abort);
		const int r = box.exec();
		m_runner->answer(r == QMessageBox::Retry ? "retry" : r == QMessageBox::Ignore ? "ignore" : "abort");
		return;
	}
	// Generic question: one button per answer
	QMessageBox box(QMessageBox::Question, title, text, QMessageBox::NoButton, this);
	if (!details.isEmpty())
		box.setDetailedText(details);
	QList<QAbstractButton*> list;
	for (const QString& b : buttons)
		list << box.addButton(b, QMessageBox::ActionRole);
	box.exec();
	const int i = (int)list.indexOf(box.clickedButton());
	m_runner->answer(i >= 0 ? buttons[i] : (buttons.contains("abort") ? QStringLiteral("abort") : QString()));
}

void MainWindow::onCancelOrClose()
{
	if (!m_busy) {
		close();
		return;
	}
	if (QMessageBox::question(this, tr("Cancel"), tr("Cancelling may leave the device in an UNUSABLE state.\n"
		"If you are sure you want to cancel, click YES. Otherwise, click NO.")) == QMessageBox::Yes) {
		m_statusText->setText(tr("Cancelling - Please wait..."));
		m_runner->cancel();
		m_close->setEnabled(false);
	}
}

void MainWindow::onHelperProgress(const QString& op, double pct, const QString& msg, quint64 done, quint64 total)
{
	if (op == "badblocks") {
		// The check has its own full bar and Rufus's status text
		setProgressText(msg, pct);
		return;
	}
	if (op != m_lastOp) {
		// Another phase has another speed
		m_lastOp = op;
		m_speedTimer.invalidate();
		m_speed = 0;
	}
	// Map phases to one bar, as Rufus's UpdateProgress does
	auto span = [pct](double from, double to) { return from + pct * (to - from) / 100; };
	double overall = pct;
	if (m_jobMode == Job::Mode::IsoExtract) {
		const double copied = m_jobVerify ? 70 : 97;
		if (op == "analyze") overall = 0;
		else if (op == "zero") overall = span(0, 2);
		else if (op == "partition") overall = span(2, 4);
		else if (op == "format") overall = span(4, 9);
		else if (op == "fixmbr") overall = span(9, 10);
		else if (op == "filecopy") overall = span(10, copied);
		else if (op == "patch") overall = span(copied, copied + 1);
		else if (op == "finalize") overall = m_jobVerify && pct < 100 ? copied + 1 : span(copied + 1, 100);
		else if (op == "verify") overall = span(copied + 1, 100);
	} else if (m_jobMode == Job::Mode::Format) {
		if (op == "analyze" || op == "zero") overall = span(0, 10);
		else if (op == "partition") overall = span(10, 20);
		else if (op == "format") overall = pct >= 100 ? 70 : 40;
		else if (op == "fixmbr") overall = span(70, 80);
		else if (op == "filecopy") overall = span(80, 90);
		else if (op == "finalize") overall = span(90, 100);
	} else {
		const double written = m_jobVerify ? 60 : 99;
		if (op == "analyze" || op == "zero") overall = span(0, 1);
		else if (op == "writeimage") overall = span(1, written);
		else if (op == "verify") overall = span(written, 99);
		else if (op == "finalize") overall = span(99, 100);
	}
	// Some steps report again a phase that has passed (the boot loader, after the files)
	overall = m_lastOverall = qMax(m_lastOverall, overall);
	if ((int)overall != m_launcherPct) {
		m_launcherPct = (int)overall;
		desktop::setLauncherProgress(overall / 100);
	}
	QString text = msg;
	if (total > 0) {
		if (!m_speedTimer.isValid() || done < m_speedBase) {
			m_speedTimer.start();
			m_speedBase = done;
		} else if (m_speedTimer.elapsed() > 1000) {
			const double inst = (double)(done - m_speedBase) * 1000.0 / (double)m_speedTimer.elapsed();
			m_speed = m_speed > 0 ? (0.7 * m_speed + 0.3 * inst) : inst;
			m_speedTimer.restart();
			m_speedBase = done;
		}
		if (m_speed > 0 && done < total) {
			const qint64 eta = (qint64)((double)(total - done) / m_speed);
			m_statusText->setText(tr("%1/s - %2 remaining").arg(formatSize((uint64_t)m_speed))
				.arg(formatDuration(eta)));
		}
	}
	setProgressText(QStringLiteral("%1: %2%").arg(text).arg(pct, 0, 'f', 1), overall);
}

void MainWindow::onHelperFinished(HelperRunner::Result result, const QString& error)
{
	using Result = HelperRunner::Result;
	QString problem = error;
	const QString savePath = m_savePath;
	if (!savePath.isEmpty()) {
		if (result == Result::Ok && ::rename(QFile::encodeName(m_savePart).constData(), QFile::encodeName(savePath).constData()) != 0) {
			// Keep what was saved, under its temporary name
			result = Result::Failed;
			problem = tr("The image was saved as '%1', but could not be renamed to '%2': %3")
				.arg(m_savePart, QFileInfo(savePath).fileName(), QString::fromLocal8Bit(strerror(errno)));
		} else if (result != Result::Ok && QFile::remove(m_savePart)) {
			logInfo(QStringLiteral("Deleted the incomplete image '%1'").arg(m_savePart));
		}
	}
	m_savePath.clear();
	m_savePart.clear();
	m_resultShown = true;  // before the controls are updated: they would show READY
	setBusy(false);
	QString title;
	switch (result) {
	case Result::Ok:
		logInfo("Operation completed successfully");
		setProgressText(tr("READY"), 100);
		title = savePath.isEmpty() ? tr("The drive is ready") : lmsg(216, "Saved %s").arg(QFileInfo(savePath).fileName());
		m_statusText->setText(m_jobVerify ? tr("DONE - the drive was verified") : savePath.isEmpty() ? tr("DONE") : title);
		QApplication::beep();
		break;
	case Result::Cancelled:
		logInfo("Operation cancelled by the user");
		setProgressText(tr("Cancelled"), 0);
		m_statusText->setText(tr("Operation cancelled by the user"));
		break;
	case Result::NotAuthorized:
		// The user closed the password dialog: nothing was done, and there is nothing to explain
		logInfo(error);
		m_resultShown = false;
		updateReadiness();
		m_statusText->setText(tr("Not started: the password was not given"));
		break;
	case Result::Failed:
		logInfo(QStringLiteral("ERROR: %1").arg(problem));
		setProgressText(tr("Failed"), 0);
		m_statusText->setText(lmsg(212, "Failed"));
		title = tr("The operation failed");
		break;
	}
	if (!title.isEmpty() && !isActiveWindow() && QSettings().value("notifications", true).toBool())
		desktop::notify(this, title, result == Result::Ok ? m_jobTarget : problem, result != Result::Ok, [this] {
			setWindowState(windowState() & ~Qt::WindowMinimized);
			raise();
			activateWindow();
		});
	QTimer::singleShot(1500, this, [this] { refreshDevices(); });
	if (result == Result::Failed)
		showError(tr("Error"), problem);
}

void MainWindow::setBusy(bool busy)
{
	m_busy = busy;
	for (QWidget* w : { static_cast<QWidget*>(m_device), static_cast<QWidget*>(m_boot),
	                    static_cast<QWidget*>(m_selectBtn), static_cast<QWidget*>(m_hashBtn),
	                    static_cast<QWidget*>(m_imageOption), static_cast<QWidget*>(m_partition),
	                    static_cast<QWidget*>(m_target), static_cast<QWidget*>(m_listUsbHdd),
	                    static_cast<QWidget*>(m_label), static_cast<QWidget*>(m_fs),
	                    static_cast<QWidget*>(m_cluster), static_cast<QWidget*>(m_quick),
	                    static_cast<QWidget*>(m_start), static_cast<QWidget*>(m_saveBtn),
	                    static_cast<QWidget*>(m_badBlocks), static_cast<QWidget*>(m_verify),
	                    static_cast<QWidget*>(m_extLabel), static_cast<QWidget*>(m_uefiValidation),
	                    static_cast<QWidget*>(m_persistRow), static_cast<QWidget*>(m_settingsBtn),
	                    static_cast<QWidget*>(m_oldBios) })
		w->setEnabled(!busy);
	m_langBtn->setEnabled(!busy && uiLocFile());
	m_labelHint->hide();
	m_passes->setEnabled(!busy && m_badBlocks->isChecked());
	m_close->setText(busy ? tr("CANCEL") : tr("CLOSE"));
	m_close->setEnabled(true);
	setAcceptDrops(!busy);
	if (busy) {
		if (!m_inhibitor.acquire(m_savePath.isEmpty() ? tr("Writing to a USB drive") : tr("Saving a USB drive")))
			logDebug("No lock against suspend");
		m_resultShown = false;
		m_lastOp.clear();
		m_lastOverall = 0;
		m_launcherPct = -1;
		m_opTimer.start();
		m_elapsedTimer.start();
		m_statusTime->setText("00:00:00");
		setProgressText(tr("Starting..."), 0);
	} else {
		m_inhibitor.release();
		desktop::setLauncherProgress(-1);
		m_elapsedTimer.stop();
		m_speedTimer.invalidate();
		m_speed = 0;
		// The options stay as they are, to write the same image to another drive
		m_selectBtn->setEnabled(comboData(m_boot, BT_IMAGE) == BT_IMAGE);
		updateControlsEnabled();
	}
}

void MainWindow::setProgressText(const QString& text, double percent)
{
	if (percent >= 0)
		m_progress->setValue((int)(percent * 10));
	m_progress->setFormat(text);
}

void MainWindow::updateElapsed()
{
	m_statusTime->setText(formatDuration(m_opTimer.elapsed() / 1000));
}

void MainWindow::closeEvent(QCloseEvent* e)
{
	if (m_busy) {
		QMessageBox::warning(this, tr("isoLX"), tr("An operation is in progress. Cancel it before closing isoLX."));
		e->ignore();
		return;
	}
	saveSettings();
	e->accept();
}

}  // namespace isolx
