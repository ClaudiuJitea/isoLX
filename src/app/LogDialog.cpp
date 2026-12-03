/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "LogDialog.h"

#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFontDatabase>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QVBoxLayout>

namespace isolx {

LogDialog::LogDialog(QWidget* parent) : QDialog(parent)
{
	setWindowTitle(tr("Log"));
	resize(720, 480);
	m_text = new QPlainTextEdit(this);
	m_text->setReadOnly(true);
	m_text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
	m_text->setLineWrapMode(QPlainTextEdit::NoWrap);
	m_text->setMaximumBlockCount(100000);

	auto* buttons = new QDialogButtonBox(this);
	auto* clear = buttons->addButton(tr("Clear"), QDialogButtonBox::ResetRole);
	auto* saveBtn = buttons->addButton(tr("Save"), QDialogButtonBox::ActionRole);
	buttons->addButton(QDialogButtonBox::Close);
	connect(clear, &QPushButton::clicked, m_text, &QPlainTextEdit::clear);
	connect(saveBtn, &QPushButton::clicked, this, &LogDialog::save);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::hide);

	auto* lay = new QVBoxLayout(this);
	lay->addWidget(m_text);
	lay->addWidget(buttons);
}

QString LogDialog::text() const
{
	return m_text->toPlainText();
}

void LogDialog::append(const QString& line)
{
	QScrollBar* sb = m_text->verticalScrollBar();
	const bool atEnd = sb->value() == sb->maximum();
	m_text->appendPlainText(line);
	if (atEnd)
		sb->setValue(sb->maximum());
}

void LogDialog::save()
{
	const QString def = QDir::homePath() + "/isolx-" + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss") + ".log";
	const QString path = QFileDialog::getSaveFileName(this, tr("Save log"), def, tr("Log files (*.log *.txt)"));
	if (path.isEmpty())
		return;
	QFile f(path);
	if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
		QMessageBox::warning(this, tr("Save log"), tr("Could not save the log: %1").arg(f.errorString()));
		return;
	}
	f.write(m_text->toPlainText().toUtf8());
}

}  // namespace isolx
