/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2025 Pete Batard (Rufus rufus.c, ui.c: main dialog behaviour)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The main window: the equivalent of Rufus's IDD_DIALOG and its message loop.
 */
#pragma once

#include "Desktop.h"
#include "HelperRunner.h"

#include "core/DeviceManager.h"
#include "core/Job.h"
#include "core/Rules.h"
#include "core/Types.h"

#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QMainWindow>
#include <QTimer>

#include <atomic>
#include <memory>

class QShortcut;
class QSlider;
class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QProgressBar;
class QPushButton;
class QToolButton;
class QWidget;

namespace isolx {

class LogDialog;
class UpdateChecker;

struct ScanResult {
	bool ok = false;
	ImageReport report;
	QString error;
};

class MainWindow : public QMainWindow {
	Q_OBJECT
public:
	explicit MainWindow(QWidget* parent = nullptr);
	~MainWindow() override;

	void setVerbose(bool v);
	void preselect(const QString& image, const QString& device);
	// An image or a drive from another isoLX process. False while this window writes a drive or asks something.
	bool openRequest(const QString& image, const QString& device);
	LogDialog* logDialog() const { return m_logDialog; }
	// For a restart in another language: what to select again
	QString currentImagePath() const;
	QString currentDevicePath() const;
	void checkUpdatesAtStartup();

signals:
	void languageChangeRequested(const QString& code);

protected:
	void closeEvent(QCloseEvent* e) override;
	void dragEnterEvent(QDragEnterEvent* e) override;
	void dropEvent(QDropEvent* e) override;
	void showEvent(QShowEvent* e) override;

private:
	void buildUi();
	QWidget* sectionHeader(const QString& title);
	void setupShortcuts();
	void loadSettings();
	void saveSettings();
	void fitHeight();  // follows the content, up to the height of the screen

	// Device list
	void refreshDevices(bool manual = false);
	const DeviceInfo* currentDevice() const;

	// Option logic (port of the rufus.c combobox handlers)
	RulesContext rulesContext() const;
	void updateBootSelection();
	void updatePartitionAndTarget(bool onlyTarget = false);
	void updateFileSystems();
	void updateClusterSizes();
	void updateLabel();
	void updateLabelHint();
	void updateControlsEnabled();
	void updateReadiness();  // what is missing before START
	void onBootTypeChanged();

	// Image
	void selectImage();
	void loadImage(const QString& path);
	void onScanFinished();
	void pasteImage();
	void showHashes();

	// Operation
	void onStart();
	bool askWriteMode(bool* ddMode);
	bool imageStillValid(const DeviceInfo& d);
	bool confirmErase(const DeviceInfo d, const Job& job);  // a copy: the list can change meanwhile
	void onSaveImage();  // Rufus SaveImage(): the 💾 button
	void onHelperQuestion(const QString& id, const QString& title, const QString& text, const QStringList& buttons,
	                      const QString& details);
	bool getBootFiles(const Job& job, Job* out);  // download part of Rufus's BootCheck()
	void onCancelOrClose();
	void onHelperProgress(const QString& op, double pct, const QString& msg, quint64 done, quint64 total);
	void onHelperFinished(HelperRunner::Result result, const QString& error);
	void showError(const QString& title, const QString& text);  // with a "Show log" button
	void showLog();
	void setBusy(bool busy);
	void setProgressText(const QString& text, double percent = -1);
	void updateElapsed();

	// Widgets
	QComboBox* m_device = nullptr;
	QToolButton* m_saveBtn = nullptr;
	QComboBox* m_boot = nullptr;
	QToolButton* m_hashBtn = nullptr;
	QPushButton* m_selectBtn = nullptr;
	QWidget* m_imageOptionRow = nullptr;
	QComboBox* m_imageOption = nullptr;
	QComboBox* m_partition = nullptr;
	QComboBox* m_target = nullptr;
	QToolButton* m_advDriveToggle = nullptr;
	QWidget* m_advDrive = nullptr;
	QCheckBox* m_listUsbHdd = nullptr;
	QCheckBox* m_uefiValidation = nullptr;
	bool m_validateMd5 = false;
	// Persistence (phase 5): Rufus's slider + size + unit, in the image option slot
	QWidget* m_persistRow = nullptr;
	QSlider* m_persistSlider = nullptr;
	QLineEdit* m_persistSize = nullptr;
	QComboBox* m_persistUnits = nullptr;
	uint64_t m_persistenceSize = 0;
	int m_persistUnit = -1;
	void updatePersistence();          // ToggleImageOptions + SetPersistenceSize
	void setPersistencePos(uint64_t pos);
	uint64_t persistenceMax() const;
	bool persistenceActive() const;      // the user's choice, kept while the checkbox is disabled
	// Windows User Experience (phase 4)
	int m_wueMask = 0;
	QString m_wueUser;
	int m_wueEditionRow = 0;
	bool m_expertMode = false;
	void updateUefiValidation();
	bool askWindowsOptions(const ImageReport& img, Job* job);
	bool checkWindowsToGo(const ImageReport& img, const DeviceInfo& d, Job* job);
	bool windowsToGo() const;
	QLineEdit* m_label = nullptr;
	QLabel* m_labelHint = nullptr;
	QComboBox* m_fs = nullptr;
	QComboBox* m_cluster = nullptr;
	QToolButton* m_advFormatToggle = nullptr;
	QWidget* m_advFormat = nullptr;
	QCheckBox* m_quick = nullptr;
	QCheckBox* m_verify = nullptr;
	QCheckBox* m_oldBios = nullptr;
	bool m_oldBiosFixes = false;  // the choice, also while the option does not apply
	QCheckBox* m_extLabel = nullptr;
	QCheckBox* m_badBlocks = nullptr;
	QComboBox* m_passes = nullptr;
	QProgressBar* m_progress = nullptr;
	QPushButton* m_start = nullptr;
	QPushButton* m_close = nullptr;
	QLabel* m_statusText = nullptr;
	QLabel* m_statusTime = nullptr;
	QToolButton* m_langBtn = nullptr;
	QToolButton* m_settingsBtn = nullptr;
	int m_fittedHeight = 0;             // the height the content asked for, last time

	LogDialog* m_logDialog = nullptr;
	UpdateChecker* m_updates = nullptr;
	void showSettings();
	HelperRunner* m_runner = nullptr;
	DeviceMonitor* m_monitor = nullptr;

	// State
	QList<DeviceInfo> m_devices;
	QStringList m_deviceKeys;           // to tell when the list changed
	int m_hiddenDevices = -1;           // that "List USB Hard Drives" would add
	std::unique_ptr<ImageReport> m_image;
	QFutureWatcher<ScanResult> m_scanWatcher;
	std::atomic_bool m_scanCancel{ false };
	QString m_nextImage;                // chosen while another one was being scanned
	uint32_t m_fsMask = 0;
	int m_selectedPartitionScheme = -1;  // last user choice (selected_pt in Rufus)
	int m_selectedFs = FS_UNKNOWN;       // last user choice (selected_fs in Rufus)
	bool m_userChangedLabel = false;
	bool m_allowDualUefiBios = false;
	bool m_useCustomMbr = true;         // Alt+A
	bool m_detectFakes = true;          // Alt+B
	QString m_savePath;                 // image being saved...
	QString m_savePart;                 // ...and the file it is written to until it is complete
	bool m_zeroDrive = false;
	bool m_busy = false;
	bool m_updating = false;
	QString m_preselectDevice;
	QString m_lastDir;
	QElapsedTimer m_opTimer;
	QTimer m_elapsedTimer;
	QElapsedTimer m_speedTimer;
	quint64 m_speedBase = 0;
	double m_speed = 0.0;
	Job::Mode m_jobMode = Job::Mode::Format;
	bool m_jobVerify = false;
	QString m_jobTarget;                // for the notification
	QString m_lastOp;
	double m_lastOverall = 0;           // the bar never goes back during an operation
	int m_launcherPct = -1;
	bool m_resultShown = false;         // the result of the last operation stays until something changes
	desktop::SleepInhibitor m_inhibitor;
};

}  // namespace isolx
