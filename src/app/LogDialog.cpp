/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "LogDialog.h"

#include <QClipboard>
#include <QDateTime>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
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
	auto* copy = buttons->addButton(tr("Copy"), QDialogButtonBox::ActionRole);
	auto* saveBtn = buttons->addButton(tr("Save"), QDialogButtonBox::ActionRole);
	buttons->addButton(QDialogButtonBox::Close);
	connect(clear, &QPushButton::clicked, m_text, &QPlainTextEdit::clear);
	connect(copy, &QPushButton::clicked, this, [this] { QGuiApplication::clipboard()->setText(text()); });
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

void LogDialog::restore(const QString& earlier)
{
	if (earlier.isEmpty())
		return;
	const QString now = text();
	m_text->setPlainText(now.isEmpty() ? earlier : earlier + "\n" + now);
	m_text->verticalScrollBar()->setValue(m_text->verticalScrollBar()->maximum());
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
	const QByteArray data = text().toUtf8() + '\n';
	QSaveFile f(path);
	if (!f.open(QIODevice::WriteOnly) || f.write(data) != data.size() || !f.commit())
		QMessageBox::warning(this, tr("Save log"), tr("Could not save the log: %1").arg(f.errorString()));
}

}  // namespace isolx
