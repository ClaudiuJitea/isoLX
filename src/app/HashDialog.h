/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Checksums of the image (Rufus hash.c), computed in the background, and compared with the
 * one published by the image's author: pasted, or found in a file next to the image.
 */
#pragma once

#include "core/Checksum.h"

#include <QDialog>
#include <QFutureWatcher>
#include <QStringList>
#include <atomic>

class QLabel;
class QLineEdit;
class QProgressBar;
class QToolButton;

namespace isolx {

class HashDialog : public QDialog {
	Q_OBJECT
public:
	HashDialog(const QString& path, QWidget* parent = nullptr);
	~HashDialog() override;

signals:
	void progressChanged(int percent);

private:
	struct Result {
		QStringList hex;  // one per HashType, empty on error
		QString error;
	};
	void updateVerdict();
	void setVerdict(const char* tone, const QString& text);

	QString m_fileName;
	QLineEdit* m_fields[HASH_COUNT];
	QToolButton* m_copy[HASH_COUNT];
	QLineEdit* m_expected = nullptr;
	QString m_expectedSource;  // the file m_expected was read from
	QLabel* m_verdict = nullptr;
	QProgressBar* m_bar = nullptr;
	Result m_result;
	QFutureWatcher<Result> m_watcher;
	std::atomic_bool m_cancel{ false };
};

}  // namespace isolx
