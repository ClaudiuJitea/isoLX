/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2012-2025 Pete Batard (Rufus IDD_UPDATE_POLICY, cheat mode settings)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Settings, saved in ~/.config/isoLX/isoLX.conf: language, update policy and the options
 * Rufus keeps behind keyboard shortcuts.
 */
#pragma once

#include <QDialog>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;

namespace isolx {

class UpdateChecker;

class SettingsDialog : public QDialog {
	Q_OBJECT
public:
	SettingsDialog(UpdateChecker* updates, QWidget* parent = nullptr);
	// Saves the settings; returns the language code if it changed (else empty)
	QString save();
	bool resetRequested() const { return m_reset; }

private:
	void updateCacheSize();
	UpdateChecker* m_updates;
	QComboBox* m_language = nullptr;
	QComboBox* m_theme = nullptr;
	QCheckBox* m_notify = nullptr;
	QCheckBox* m_eject = nullptr;
	QComboBox* m_frequency = nullptr;
	QLineEdit* m_updateUrl = nullptr;
	QCheckBox* m_customMbr = nullptr;
	QCheckBox* m_fakes = nullptr;
	QCheckBox* m_dualBoot = nullptr;
	QCheckBox* m_expert = nullptr;
	QLabel* m_cacheSize = nullptr;
	QPushButton* m_deleteCache = nullptr;
	bool m_reset = false;
};

}  // namespace isolx
