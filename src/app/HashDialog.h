/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * MD5, SHA-1, SHA-256 and SHA-512 of the selected image (Rufus's hash.c dialog).
 */
#pragma once

#include <QDialog>
#include <QFutureWatcher>
#include <atomic>

class QLineEdit;
class QProgressBar;

namespace isolx {

class HashDialog : public QDialog {
	Q_OBJECT
public:
	HashDialog(const QString& path, QWidget* parent = nullptr);
	~HashDialog() override;

signals:
	void progressChanged(int percent);

private:
	QLineEdit* m_fields[4];
	QProgressBar* m_bar;
	QFutureWatcher<QStringList> m_watcher;
	std::atomic_bool m_cancel{ false };
};

}  // namespace isolx
