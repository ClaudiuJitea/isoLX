/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "core/Log.h"

#include <QMutex>
#include <cstdarg>
#include <cstdio>

namespace isolx {

static QMutex g_mutex;
static LogSink g_sink;
static bool g_verbose = false;

void setLogSink(LogSink sink)
{
	QMutexLocker lock(&g_mutex);
	g_sink = std::move(sink);
}

void logInfo(const QString& msg)
{
	QMutexLocker lock(&g_mutex);
	if (g_sink)
		g_sink(msg);
	else
		fprintf(stderr, "%s\n", msg.toUtf8().constData());
}

void logf(const char* fmt, ...)
{
	char buf[4096];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	logInfo(QString::fromUtf8(buf));
}

void setVerbose(bool v) { g_verbose = v; }
bool verbose() { return g_verbose; }

void logDebug(const QString& msg)
{
	if (g_verbose)
		logInfo(msg);
}

}  // namespace isolx
