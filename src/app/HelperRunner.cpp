/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "HelperRunner.h"

#include <QFileInfo>

#include <QJsonArray>

#include "core/Util.h"

#include <QJsonDocument>
#include <QJsonObject>

#include <unistd.h>

namespace isolx {

HelperRunner::HelperRunner(QObject* parent) : QObject(parent)
{
	m_proc.setProcessChannelMode(QProcess::SeparateChannels);
	connect(&m_proc, &QProcess::readyReadStandardOutput, this, &HelperRunner::onReadyRead);
	connect(&m_proc, &QProcess::readyReadStandardError, this, [this] {
		const QString err = QString::fromUtf8(m_proc.readAllStandardError()).trimmed();
		if (!err.isEmpty())
			emit logLine(err);
	});
	connect(&m_proc, &QProcess::finished, this, &HelperRunner::onFinished);
	// The helper exits right after its result: don't wait forever if it doesn't
	m_exitTimeout.setSingleShot(true);
	m_exitTimeout.setInterval(10000);
	connect(&m_exitTimeout, &QTimer::timeout, this, &HelperRunner::finish);
}

HelperRunner::~HelperRunner()
{
	if (isRunning()) {
		cancel();
		m_proc.waitForFinished(5000);
	}
}

bool HelperRunner::start(const Job& job, QString* error)
{
	if (isRunning()) {
		*error = "The previous operation is still ending. Try again in a few seconds.";
		return false;
	}
	const QString helper = findHelper();
	if (helper.isEmpty()) {
		*error = "Could not find isolx-helper. Reinstall isoLX.";
		return false;
	}
	QString program;
	QStringList args;
	if (geteuid() == 0) {
		program = helper;
	} else {
		program = findTool("pkexec");
		if (program.isEmpty()) {
			*error = "pkexec (polkit) is required to write to drives. Install polkit, or run isoLX with sudo.";
			return false;
		}
		// In an AppImage the helper is on a FUSE mount that root cannot read: root runs the
		// AppImage file itself, extracted, and its AppRun starts the helper
		const QString appImage = qEnvironmentVariable("APPIMAGE");
		if (!appImage.isEmpty() && QFileInfo(appImage).isAbsolute() && QFileInfo(appImage).isFile())
			args << appImage << "--appimage-extract-and-run" << "--isolx-helper";
		else
			args << helper;
	}
	m_buf.clear();
	m_gotDone = false;
	m_finished = false;
	m_cancelRequested = false;
	emit logLine(QStringLiteral("Starting %1 %2").arg(program, args.join(' ')));
	m_proc.start(program, args);
	if (!m_proc.waitForStarted(10000)) {
		m_finished = true;
		*error = QStringLiteral("Could not start the helper: %1").arg(m_proc.errorString());
		return false;
	}
	QByteArray line = QJsonDocument(job.toJson()).toJson(QJsonDocument::Compact);
	line.append('\n');
	m_proc.write(line);
	return true;
}

void HelperRunner::cancel()
{
	if (!isRunning())
		return;
	m_cancelRequested = true;
	// The helper runs as root: we can't signal it, so ask through stdin
	m_proc.write("cancel\n");
	m_proc.closeWriteChannel();
}

void HelperRunner::answer(const QString& value)
{
	if (!isRunning() || m_cancelRequested)
		return;
	QByteArray line = QJsonDocument(QJsonObject{ { "t", "answer" }, { "v", value } }).toJson(QJsonDocument::Compact);
	line.append('\n');
	m_proc.write(line);
}

void HelperRunner::onReadyRead()
{
	m_buf += m_proc.readAllStandardOutput();
	int nl;
	while ((nl = m_buf.indexOf('\n')) >= 0) {
		const QByteArray line = m_buf.left(nl);
		m_buf.remove(0, nl + 1);
		handleLine(line);
	}
}

void HelperRunner::handleLine(const QByteArray& line)
{
	const QJsonDocument doc = QJsonDocument::fromJson(line);
	if (!doc.isObject()) {
		// pkexec messages and the like
		const QString s = QString::fromUtf8(line).trimmed();
		if (!s.isEmpty())
			emit logLine(s);
		return;
	}
	const QJsonObject o = doc.object();
	const QString t = o["t"].toString();
	if (t == "log") {
		emit logLine(o["msg"].toString());
	} else if (t == "status") {
		emit statusText(o["msg"].toString());
	} else if (t == "progress") {
		emit progress(o["op"].toString(), o["pct"].toDouble(), o["msg"].toString(),
			o["done"].toString().toULongLong(), o["total"].toString().toULongLong());
	} else if (t == "ask") {
		QStringList buttons;
		for (const auto& b : o["buttons"].toArray())
			buttons << b.toString();
		emit question(o["id"].toString(), o["title"].toString(), o["text"].toString(), buttons, o["details"].toString());
	} else if (t == "done") {
		m_gotDone = true;
		m_doneOk = o["ok"].toBool();
		m_doneError = o["error"].toString();
		m_exitTimeout.start();
	}
}

void HelperRunner::onFinished(int exitCode, QProcess::ExitStatus status)
{
	onReadyRead();
	if (m_finished)
		return;
	if (m_gotDone) {
		finish();
		return;
	}
	// No result: the helper didn't start, or it didn't get to the end
	m_finished = true;
	if (status != QProcess::NormalExit)
		emit finished(Result::Failed, "The helper crashed");
	else if (exitCode == 126)  // pkexec: the password dialog was dismissed
		emit finished(Result::NotAuthorized, "Authentication was cancelled");
	else if (exitCode == 127)
		emit finished(Result::Failed, "Not authorized to write to drives (polkit denied the request)");
	else if (m_cancelRequested)
		emit finished(Result::Cancelled, "Cancelled");
	else
		emit finished(Result::Failed, QStringLiteral("The helper exited unexpectedly (code %1)").arg(exitCode));
}

void HelperRunner::finish()
{
	m_exitTimeout.stop();
	if (m_finished)
		return;
	m_finished = true;
	emit finished(m_doneOk ? Result::Ok : m_doneError == "Cancelled" ? Result::Cancelled : Result::Failed, m_doneError);
}

}  // namespace isolx
