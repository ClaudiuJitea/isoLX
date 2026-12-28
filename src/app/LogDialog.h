/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <QDialog>

class QPlainTextEdit;

namespace isolx {

class LogDialog : public QDialog {
	Q_OBJECT
public:
	explicit LogDialog(QWidget* parent = nullptr);
	QString text() const;
	// Puts the text of an earlier log before the current one
	void restore(const QString& earlier);

public slots:
	void append(const QString& line);

private:
	void save();
	QPlainTextEdit* m_text;
};

}  // namespace isolx
