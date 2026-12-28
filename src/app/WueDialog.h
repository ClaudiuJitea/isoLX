/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2012-2026 Pete Batard (Rufus rufus.c BootCheck, stdlg.c SelectionDialog)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * "Windows User Experience" dialog: the options offered for Windows 10/11 media.
 */
#pragma once

#include "core/Types.h"

#include <QDialog>
#include <QList>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QVBoxLayout;

namespace isolx {

class WueDialog : public QDialog {
	Q_OBJECT

public:
	// 'mask' preselects options (UNATTEND_* flags); S-Mode is only offered in expert mode
	// windowsToGo: the options of a Windows that runs from the drive, and the edition to install
	WueDialog(const ImageReport& img, bool windowsToGo, int mask, bool expertMode, const QString& username, int editionIndex,
	          QWidget* parent = nullptr);

	int flags() const { return m_flags; }        // valid after accept()
	int offeredMask() const { return m_offered; } // options that were shown
	QString username() const;
	int editionIndex() const;                     // the /IMAGE/INDEX of the selected edition
	int editionRow() const;

	void accept() override;

private:
	struct Option {
		int flag;
		QCheckBox* box;
	};
	void addOption(int flag, const QString& text, const QString& tip, QWidget* extra = nullptr);
	QCheckBox* box(int flag) const;
	void updateSilentVisibility();
	void checkUsername();
	bool confirmSilent();

	QList<Option> m_options;
	QLineEdit* m_user = nullptr;
	QLabel* m_userHint = nullptr;
	QPushButton* m_ok = nullptr;
	QComboBox* m_edition = nullptr;
	QWidget* m_silentRow = nullptr;
	int m_offered = 0;
	int m_flags = 0;
	QVBoxLayout* m_list = nullptr;
};

}  // namespace isolx
