/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "HashDialog.h"

#include <QCryptographicHash>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFormLayout>
#include <QLineEdit>
#include <QProgressBar>
#include <QVBoxLayout>
#include <QtConcurrent>

namespace isolx {

HashDialog::HashDialog(const QString& path, QWidget* parent) : QDialog(parent)
{
	setWindowTitle(tr("Checksums - %1").arg(QFileInfo(path).fileName()));
	setMinimumWidth(720);
	auto* form = new QFormLayout;
	static const char* const names[] = { "MD5", "SHA1", "SHA256", "SHA512" };
	for (int i = 0; i < 4; i++) {
		m_fields[i] = new QLineEdit(this);
		m_fields[i]->setReadOnly(true);
		m_fields[i]->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
		m_fields[i]->setPlaceholderText(tr("Computing..."));
		form->addRow(names[i], m_fields[i]);
	}
	m_bar = new QProgressBar(this);
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok, this);
	connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
	auto* lay = new QVBoxLayout(this);
	lay->addLayout(form);
	lay->addWidget(m_bar);
	lay->addWidget(buttons);

	connect(this, &HashDialog::progressChanged, m_bar, &QProgressBar::setValue, Qt::QueuedConnection);
	connect(&m_watcher, &QFutureWatcher<QStringList>::finished, this, [this] {
		const QStringList r = m_watcher.result();
		for (int i = 0; i < 4 && i < r.size(); i++)
			m_fields[i]->setText(r[i]);
		if (r.size() == 1)
			m_fields[0]->setText(r[0]);
		m_bar->hide();
	});
	m_watcher.setFuture(QtConcurrent::run([this, path]() -> QStringList {
		QFile f(path);
		if (!f.open(QIODevice::ReadOnly))
			return { tr("Error: %1").arg(f.errorString()) };
		QCryptographicHash h[4] = { QCryptographicHash(QCryptographicHash::Md5),
			QCryptographicHash(QCryptographicHash::Sha1), QCryptographicHash(QCryptographicHash::Sha256),
			QCryptographicHash(QCryptographicHash::Sha512) };
		QByteArray buf(4 * 1024 * 1024, '\0');
		const qint64 total = f.size();
		qint64 done = 0;
		int lastPct = -1;
		while (!m_cancel) {
			qint64 n = f.read(buf.data(), buf.size());
			if (n <= 0)
				break;
			// The four hashes in parallel, as Rufus does with its threads
			QByteArrayView v(buf.constData(), n);
			QList<QFuture<void>> fs;
			for (auto& hh : h)
				fs << QtConcurrent::run([&hh, v] { hh.addData(v); });
			for (auto& fu : fs)
				fu.waitForFinished();
			done += n;
			int pct = total ? (int)(100 * done / total) : 100;
			if (pct != lastPct)
				emit progressChanged(lastPct = pct);
		}
		QStringList out;
		for (auto& hh : h)
			out << QString::fromLatin1(hh.result().toHex());
		return out;
	}));
}

HashDialog::~HashDialog()
{
	m_cancel = true;
	m_watcher.waitForFinished();
}

}  // namespace isolx
