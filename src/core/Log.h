/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Logging: the equivalent of Rufus's uprintf(). The GUI routes it to the log
 * dialog; the helper routes it to its stdout protocol.
 */
#pragma once

#include <QString>
#include <functional>

namespace isolx {

using LogSink = std::function<void(const QString&)>;

void setLogSink(LogSink sink);
void logInfo(const QString& msg);
// printf-style helper for code ported from C
void logf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
// Verbose messages, only printed when verbose logging is on
void setVerbose(bool v);
bool verbose();
void logDebug(const QString& msg);

}  // namespace isolx
