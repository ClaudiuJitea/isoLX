/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "Protocol.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QMutex>

#include <QJsonArray>

#include <atomic>
#include <condition_variable>
#include <mutex>
#include <cstdio>
#include <thread>
#include <unistd.h>

namespace isolx::proto {

static QMutex g_out;
static std::atomic_bool g_cancel{ false };
static std::mutex g_answerMutex;
static std::condition_variable g_answerCv;
static QString g_answer;
static bool g_hasAnswer = false;

static const char* opName(Op op)
{
	static const char* const names[] = { "analyze", "badblocks", "zero", "partition", "format", "createfs",
		"fixmbr", "filecopy", "patch", "finalize", "writeimage", "verify" };
	return names[op];
}

static void sendLine(const QJsonObject& o)
{
	QMutexLocker lock(&g_out);
	QByteArray line = QJsonDocument(o).toJson(QJsonDocument::Compact);
	line.append('\n');
	size_t off = 0;
	while (off < (size_t)line.size()) {
		ssize_t w = write(STDOUT_FILENO, line.constData() + off, line.size() - off);
		if (w <= 0)
			break;
		off += (size_t)w;
	}
}

void log(const QString& msg)
{
	sendLine({ { "t", "log" }, { "msg", msg } });
}

void status(const QString& msg)
{
	sendLine({ { "t", "status" }, { "msg", msg } });
}

void progress(Op op, double percent, const QString& msg)
{
	sendLine({ { "t", "progress" }, { "op", opName(op) }, { "pct", percent }, { "msg", msg } });
}

void progressBytes(Op op, uint64_t done, uint64_t total, const QString& msg)
{
	double pct = total ? (100.0 * (double)done / (double)total) : 0.0;
	sendLine({ { "t", "progress" }, { "op", opName(op) }, { "pct", pct }, { "msg", msg },
		{ "done", QString::number(done) }, { "total", QString::number(total) } });
}

void done(bool ok, const QString& error)
{
	QJsonObject o{ { "t", "done" }, { "ok", ok } };
	if (!ok)
		o["error"] = error;
	sendLine(o);
}

bool readJobLine(QByteArray* line)
{
	char c;
	while (true) {
		ssize_t r = read(STDIN_FILENO, &c, 1);
		if (r <= 0)
			return false;
		if (c == '\n')
			return true;
		line->append(c);
		if (line->size() > 1024 * 1024)
			return false;
	}
}

QString ask(const QString& id, const QString& title, const QString& text, const QStringList& buttons,
           const QString& details)
{
	{
		std::lock_guard<std::mutex> lock(g_answerMutex);
		g_hasAnswer = false;
	}
	sendLine({ { "t", "ask" }, { "id", id }, { "title", title }, { "text", text },
		{ "buttons", QJsonArray::fromStringList(buttons) }, { "details", details } });
	std::unique_lock<std::mutex> lock(g_answerMutex);
	g_answerCv.wait(lock, [] { return g_hasAnswer || g_cancel.load(); });
	if (!g_hasAnswer)
		return QString();
	const QString a = g_answer;
	return buttons.contains(a) ? a : QString();
}

static void wakeAll()
{
	std::lock_guard<std::mutex> lock(g_answerMutex);
	g_answerCv.notify_all();
}

void startCancelWatcher()
{
	std::thread([] {
		QByteArray buf;
		char chunk[256];
		while (true) {
			ssize_t r = read(STDIN_FILENO, chunk, sizeof(chunk));
			if (r <= 0) {
				// The GUI went away: never keep writing to a drive unattended
				g_cancel = true;
				wakeAll();
				return;
			}
			buf.append(chunk, (int)r);
			int nl;
			while ((nl = buf.indexOf('\n')) >= 0) {
				const QByteArray line = buf.left(nl).trimmed();
				buf.remove(0, nl + 1);
				if (line == "cancel") {
					g_cancel = true;
					wakeAll();
					return;
				}
				const QJsonObject o = QJsonDocument::fromJson(line).object();
				if (o["t"].toString() == "answer") {
					std::lock_guard<std::mutex> lock(g_answerMutex);
					g_answer = o["v"].toString();
					g_hasAnswer = true;
					g_answerCv.notify_all();
				}
			}
			if (buf.size() > 65536)
				buf.clear();
		}
	}).detach();
}

bool cancelled()
{
	return g_cancel.load();
}

void requestCancel()
{
	g_cancel = true;
	wakeAll();
}

}  // namespace isolx::proto
