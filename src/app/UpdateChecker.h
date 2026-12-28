/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2012-2025 Pete Batard (Rufus net.c CheckForUpdates(), IDD_NEW_VERSION)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include "core/UpdateInfo.h"

#include <QDialog>
#include <QObject>

class QNetworkAccessManager;
class QWidget;

namespace isolx {

class UpdateChecker : public QObject {
	Q_OBJECT
public:
	explicit UpdateChecker(QObject* parent = nullptr);
	// The URL in use: the "updateUrl" setting, else the built-in one. Empty: no update check.
	static QString url();
	// At startup: asks the update policy once (Rufus MSG_004), then checks if due
	void checkAtStartup(QWidget* parent);
	// "Check Now": always checks, and reports "no new version" and errors too
	void checkNow(QWidget* parent, const QString& url);

signals:
	void status(const QString& text);

private:
	void check(QWidget* parent, const QString& url, bool manual);
	QNetworkAccessManager* m_nam;
	bool m_running = false;
};

// Rufus's IDD_NEW_VERSION: versions, release notes and a Download button (opens a browser)
class NewVersionDialog : public QDialog {
	Q_OBJECT
public:
	NewVersionDialog(const UpdateInfo& info, QWidget* parent = nullptr);
};

}  // namespace isolx
