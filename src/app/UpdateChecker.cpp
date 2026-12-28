/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2012-2025 Pete Batard (Rufus net.c CheckForUpdates(), IDD_NEW_VERSION)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "UpdateChecker.h"

#include "core/Localization.h"
#include "core/Log.h"

#include <QDateTime>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QGroupBox>
#include <QLabel>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QSettings>
#include <QSysInfo>
#include <QUrl>
#include <QVBoxLayout>

namespace isolx {

UpdateChecker::UpdateChecker(QObject* parent) : QObject(parent), m_nam(new QNetworkAccessManager(this)) {}

QString UpdateChecker::url()
{
	const QString u = QSettings().value("updateUrl").toString().trimmed();
	return u.isEmpty() ? defaultUpdateUrl() : u;
}

void UpdateChecker::checkAtStartup(QWidget* parent)
{
	if (url().isEmpty())
		return;
	QSettings s;
	// Rufus asks once whether update checks are allowed
	if (!s.contains("updateInterval")) {
		const auto r = QMessageBox::question(parent, lmsg(4, "Rufus update policy"),
			lmsg(5, "Do you want to allow Rufus to check for application updates online?"));
		s.setValue("updateInterval", r == QMessageBox::Yes ? (int)UPDATE_DAILY : (int)UPDATE_DISABLED);
	}
	const int interval = s.value("updateInterval").toInt();
	if (updateCheckDue(interval, s.value("lastUpdateCheck").toDateTime(), QDateTime::currentDateTimeUtc()))
		check(parent, url(), false);
}

void UpdateChecker::checkNow(QWidget* parent, const QString& url)
{
	check(parent, url.isEmpty() ? defaultUpdateUrl() : url, true);
}

void UpdateChecker::check(QWidget* parent, const QString& u, bool manual)
{
	if (m_running || u.isEmpty())
		return;
	const QUrl qurl(u);
	if (!qurl.isValid() || (qurl.scheme() != "https" && qurl.scheme() != "http")) {
		logInfo(QStringLiteral("Updates: invalid URL '%1'").arg(u));
		if (manual)
			QMessageBox::warning(parent, tr("Check for updates"), tr("'%1' is not a valid web address.").arg(u));
		return;
	}
	m_running = true;
	emit status(lmsg(243, "Checking for Rufus updates..."));
	logInfo(QStringLiteral("Checking for updates at %1").arg(u));
	QNetworkRequest req(qurl);
	// Only the application name and version: no user or system details
	req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("isoLX/%1").arg(ISOLX_VERSION));
	req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
	req.setTransferTimeout(15000);
	QNetworkReply* reply = m_nam->get(req);
	QPointer<QWidget> p(parent);
	connect(reply, &QNetworkReply::finished, this, [this, reply, p, manual] {
		reply->deleteLater();
		m_running = false;
		auto fail = [this, p, manual](const QString& text) {
			emit status(text);
			if (manual && p)
				QMessageBox::warning(p, tr("Check for updates"), text);
		};
		QSettings().setValue("lastUpdateCheck", QDateTime::currentDateTimeUtc());
		if (reply->error() != QNetworkReply::NoError) {
			logInfo(QStringLiteral("Updates: %1").arg(reply->errorString()));
			// The server answered (404...): no version data; else no connection
			fail(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).isValid()
				? lmsg(245, "Updates: Unable to access version data")
				: lmsg(244, "Updates: Unable to connect to the internet"));
			return;
		}
		const QByteArray data = reply->read(64 * 1024 + 1);
		UpdateInfo info;
		if (!parseUpdateFile(data, QSysInfo::currentCpuArchitecture(), &info)) {
			fail(lmsg(245, "Updates: Unable to access version data"));
			return;
		}
		logInfo(QStringLiteral("Latest version: %1 (this one: %2)").arg(info.versionString(), ISOLX_VERSION));
		if (!isNewer(info, ISOLX_VERSION)) {
			emit status(lmsg(247, "No new version of Rufus was found"));
			if (manual && p)
				QMessageBox::information(p, lmsg(247, "No new version of Rufus was found"),
					lmsg(247, "No new version of Rufus was found"));
			return;
		}
		emit status(lmsg(246, "A new version of Rufus is available!"));
		if (p)
			NewVersionDialog(info, p).exec();
	});
}

NewVersionDialog::NewVersionDialog(const UpdateInfo& info, QWidget* parent) : QDialog(parent)
{
	setWindowTitle(tr("Check For Updates - isoLX"));
	auto* v = new QVBoxLayout(this);
	auto* avail = new QLabel(tr("A newer version is available. Please download the latest version!"));
	avail->setWordWrap(true);
	QFont f = avail->font();
	f.setBold(true);
	avail->setFont(f);
	v->addWidget(avail);
	// MSG_018/019 have "%d.%d (Build %d)": isoLX versions are major.minor.patch
	const QStringList cur = QStringLiteral(ISOLX_VERSION).split('.');
	auto ver = [](const QString& fmt, int a, int b, int c) { return QString(fmt).arg(a).arg(b).arg(c); };
	v->addWidget(new QLabel(ver(lmsg(18, "Your version: %d.%d (Build %d)"), cur.value(0).toInt(), cur.value(1).toInt(),
	                            cur.value(2).toInt())));
	v->addWidget(new QLabel(ver(lmsg(19, "Latest version: %d.%d (Build %d)"), info.version[0], info.version[1],
	                            info.version[2])));
	auto* notesBox = new QGroupBox(tr("Release Notes"));
	auto* nl = new QVBoxLayout(notesBox);
	auto* notes = new QPlainTextEdit(info.releaseNotes);
	notes->setReadOnly(true);
	nl->addWidget(notes);
	v->addWidget(notesBox, 1);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
	if (!info.downloadUrl.isEmpty()) {
		auto* dl = buttons->addButton(tr("Download"), QDialogButtonBox::AcceptRole);
		const QString url = info.downloadUrl;
		connect(dl, &QPushButton::clicked, this, [url] { QDesktopServices::openUrl(QUrl(url)); });
	}
	connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
	v->addWidget(buttons);
	resize(480, 360);
}

}  // namespace isolx
