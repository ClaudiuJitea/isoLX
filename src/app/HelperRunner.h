/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Starts isolx-helper through pkexec, sends it the job and turns its JSON
 * lines into signals.
 */
#pragma once

#include "core/Job.h"

#include <QObject>
#include <QProcess>
#include <QTimer>

namespace isolx {

class HelperRunner : public QObject {
	Q_OBJECT
public:
	explicit HelperRunner(QObject* parent = nullptr);
	~HelperRunner() override;
	enum class Result { Ok, Failed, Cancelled, NotAuthorized };
	bool start(const Job& job, QString* error);
	void cancel();
	void answer(const QString& value);  // reply to question()
	bool isRunning() const { return m_proc.state() != QProcess::NotRunning; }

signals:
	void logLine(const QString& msg);
	void statusText(const QString& msg);
	void progress(const QString& op, double percent, const QString& msg, quint64 done, quint64 total);
	// Once the helper has exited: the drive is free, and another job can be started
	void finished(HelperRunner::Result result, const QString& error);
	// The helper waits for answer() with one of 'buttons'
	void question(const QString& id, const QString& title, const QString& text, const QStringList& buttons,
	              const QString& details);

private:
	void onReadyRead();
	void onFinished(int exitCode, QProcess::ExitStatus status);
	void handleLine(const QByteArray& line);

	QProcess m_proc;
	QByteArray m_buf;
	void finish();
	bool m_gotDone = false;
	bool m_finished = true;
	bool m_doneOk = false;
	QString m_doneError;
	QTimer m_exitTimeout;
	bool m_cancelRequested = false;
};

}  // namespace isolx
