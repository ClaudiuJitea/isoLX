/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Helper <-> GUI protocol. The GUI writes one JSON job line to stdin, then may
 * write "cancel" (or close stdin) to cancel, or {"t":"answer","v":...} lines to
 * answer the helper's questions. The helper writes one JSON object per line to
 * stdout: log, progress, status, ask (a question) and a final done message.
 */
#pragma once

#include <QString>
#include <QStringList>

namespace isolx::proto {

// Progress phases, the OP_* of Rufus
enum Op { OP_ANALYZE, OP_BADBLOCKS, OP_ZERO_MBR, OP_PARTITION, OP_FORMAT, OP_CREATE_FS,
          OP_FIX_MBR, OP_FILE_COPY, OP_PATCH, OP_FINALIZE, OP_WRITE_IMAGE, OP_VERIFY };

void log(const QString& msg);
void status(const QString& msg);
void progress(Op op, double percent, const QString& msg = QString());
// Progress with byte counts and speed (the GUI derives ETA)
void progressBytes(Op op, uint64_t done, uint64_t total, const QString& msg);
void done(bool ok, const QString& error = QString());
// Asks the GUI and waits for the answer: one of 'buttons' ("abort", "retry", "ignore"...).
// Returns an empty string when the operation is cancelled meanwhile. 'details' is
// extra text the GUI may save (the bad blocks report).
QString ask(const QString& id, const QString& title, const QString& text, const QStringList& buttons,
            const QString& details = QString());

// Reads the job line from stdin. Must be called before startCancelWatcher().
bool readJobLine(QByteArray* line);
// Starts a thread that sets the cancel flag on "cancel" or EOF on stdin.
void startCancelWatcher();
bool cancelled();
void requestCancel();

}  // namespace isolx::proto
