/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2012-2026 Pete Batard (Rufus net.c: DownloadSignedFile)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "Downloader.h"
#include "core/Localization.h"

#include "core/Log.h"

#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProgressDialog>
#include <QSaveFile>
#include <QTimer>

namespace isolx {

namespace {

constexpr qint64 kMaxSize = 8 * 1024 * 1024;  // boot files are small

// GET url into *data. Returns the HTTP status (0 on network error or cancel).
int fetch(QNetworkAccessManager& nam, QProgressDialog& dlg, const QString& url, QByteArray* data, QString* error)
{
	QNetworkRequest req{ QUrl(url) };
	req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("isoLX/%1").arg(ISOLX_VERSION));
	req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
	req.setTransferTimeout(30000);
	QNetworkReply* reply = nam.get(req);
	QEventLoop loop;
	QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
	QObject::connect(&dlg, &QProgressDialog::canceled, reply, &QNetworkReply::abort);
	bool tooLarge = false;
	QObject::connect(reply, &QNetworkReply::downloadProgress, &dlg, [&dlg, &tooLarge, reply](qint64 got, qint64 total) {
		if (got > kMaxSize) {
			tooLarge = true;
			reply->abort();
			return;
		}
		if (total > 0) {
			dlg.setMaximum(1000);
			dlg.setValue((int)(got * 1000 / total));
		}
	});
	loop.exec();
	const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
	if (reply->error() == QNetworkReply::NoError && status == 200) {
		*data = reply->readAll();
	} else if (reply->error() == QNetworkReply::OperationCanceledError) {
		*error = dlg.wasCanceled() ? QObject::tr("Download cancelled") : tooLarge ? QObject::tr("File too large")
		                           : QObject::tr("The server stopped responding");
	} else {
		*error = reply->errorString();
	}
	const bool answered = reply->error() == QNetworkReply::NoError || status == 404;
	reply->deleteLater();
	return answered ? status : 0;
}

bool save(const QString& path, const QByteArray& data, QString* error)
{
	QDir().mkpath(QFileInfo(path).absolutePath());
	QSaveFile f(path);
	if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit()) {
		*error = QObject::tr("Could not save '%1': %2").arg(path, f.errorString());
		return false;
	}
	return true;
}

}  // namespace

bool downloadBootFile(QWidget* parent, const BootFileNeed& need, QString* localPath, QString* error, bool* notFound)
{
	*notFound = false;
	QNetworkAccessManager nam;
	QProgressDialog dlg(lmsg(85, "Downloading %s").arg(need.name), QObject::tr("Cancel"), 0, 0, parent);
	dlg.setWindowTitle(QObject::tr("Download"));
	dlg.setWindowModality(Qt::WindowModal);
	dlg.setMinimumDuration(0);
	dlg.setValue(0);

	QStringList candidates{ need.relPath };
	candidates += need.fallbackRelPaths;
	int notFoundCount = 0;
	for (const QString& rel : candidates) {
		const QString url = QStringLiteral("%1/%2").arg(kFilesUrl, rel);
		logInfo(QStringLiteral("Downloading %1").arg(url));
		dlg.setLabelText(lmsg(85, "Downloading %s").arg(url));
		QByteArray data, sig;
		const int status = fetch(nam, dlg, url, &data, error);
		if (dlg.wasCanceled())
			return false;
		if (status == 404) {
			logInfo(QStringLiteral("  %1 was not found on the server").arg(rel));
			notFoundCount++;
			continue;
		}
		if (status != 200) {
			logInfo(QStringLiteral("  Download failed: %1").arg(*error));
			return false;
		}
		// The signature (DownloadSignedFile): without a valid one, only files in the DB are kept
		QString sigErr;
		const bool hasSig = fetch(nam, dlg, url + ".sig", &sig, &sigErr) == 200 && sig.size() == kRsaSignatureSize;
		if (dlg.wasCanceled())
			return false;
		const bool sigOk = hasSig && verifyRufusSignature(data, sig);
		const bool known = isKnownBootFile(data);
		logInfo(QStringLiteral("  Got %1 bytes, signature %2, %3")
			.arg(data.size()).arg(sigOk ? "valid" : (hasSig ? "INVALID" : "missing"), known ? "known file ✓" : "unknown file ✗"));
		if (!sigOk && !known) {
			*error = QObject::tr("The signature of the downloaded file '%1' is not valid. The file was not used.").arg(rel);
			return false;
		}
		const QString dest = bootFilesCacheDir() + "/" + need.relPath;
		if (!save(dest, data, error) || (hasSig && !save(dest + ".sig", sig, error)))
			return false;
		if (rel != need.relPath) {
			// Also keep it under the name that was found, as Rufus does
			const QString alt = bootFilesCacheDir() + "/" + rel;
			QString ignored;
			save(alt, data, &ignored);
			if (hasSig)
				save(alt + ".sig", sig, &ignored);
		}
		logInfo(QStringLiteral("  Saved as %1").arg(dest));
		*localPath = dest;
		return true;
	}
	*notFound = notFoundCount == candidates.size();
	*error = QObject::tr("'%1' was not found on the server").arg(need.name);
	return false;
}

}  // namespace isolx
