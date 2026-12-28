/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "HashDialog.h"
#include "Theme.h"

#include "core/Localization.h"

#include <QClipboard>
#include <QCryptographicHash>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGridLayout>
#include <QGuiApplication>
#include <QLabel>
#include <QLineEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QtConcurrent>

namespace isolx {

HashDialog::HashDialog(const QString& path, QWidget* parent) : QDialog(parent), m_fileName(QFileInfo(path).fileName())
{
	setWindowTitle(tr("Checksums - %1").arg(m_fileName));
	setMinimumWidth(480);
	const QFont fixed = QFontDatabase::systemFont(QFontDatabase::FixedFont);
	auto* grid = new QGridLayout;
	grid->setHorizontalSpacing(10);
	grid->setColumnStretch(1, 1);
	for (int i = 0; i < HASH_COUNT; i++) {
		m_fields[i] = new QLineEdit(this);
		m_fields[i]->setReadOnly(true);
		m_fields[i]->setFont(fixed);
		m_fields[i]->setPlaceholderText(tr("Computing..."));
		auto* label = new QLabel(QLatin1String(hashName(i)));
		label->setBuddy(m_fields[i]);
		m_copy[i] = new QToolButton;
		m_copy[i]->setIcon(theme::icon("copy"));
		m_copy[i]->setIconSize(QSize(18, 18));
		m_copy[i]->setToolTip(tr("Copy"));
		m_copy[i]->setAccessibleName(tr("Copy") + " " + QLatin1String(hashName(i)));
		m_copy[i]->setEnabled(false);
		connect(m_copy[i], &QToolButton::clicked, this, [this, i] {
			QGuiApplication::clipboard()->setText(m_fields[i]->text());
		});
		grid->addWidget(label, i, 0);
		grid->addWidget(m_fields[i], i, 1);
		grid->addWidget(m_copy[i], i, 2);
	}
	m_bar = new QProgressBar(this);

	// The comparison
	auto* label = new QLabel(tr("Expected checksum"));
	label->setObjectName("fieldLabel");
	m_expected = new QLineEdit;
	m_expected->setFont(fixed);
	m_expected->setClearButtonEnabled(false);
	m_expected->setPlaceholderText(tr("Paste the checksum published with the image"));
	label->setBuddy(m_expected);
	auto* paste = new QPushButton(tr("Paste"));
	paste->setAutoDefault(false);
	auto* row = new QHBoxLayout;
	row->addWidget(m_expected, 1);
	row->addWidget(paste);
	m_verdict = new QLabel;
	m_verdict->setWordWrap(true);
	m_verdict->setTextFormat(Qt::PlainText);
	m_verdict->setMinimumHeight(m_verdict->fontMetrics().height() + 4);
	connect(m_expected, &QLineEdit::textEdited, this, [this] {
		m_expectedSource.clear();
		updateVerdict();
	});
	connect(paste, &QPushButton::clicked, this, [this] {
		// A whole SHA256SUMS can be pasted: keep the line about this image
		const QString text = QGuiApplication::clipboard()->text();
		const ExpectedHash e = parseExpectedHash(text, m_fileName);
		m_expected->setText(e.isValid() ? e.hex : text.simplified().left(200));
		m_expected->setCursorPosition(0);
		m_expectedSource.clear();
		updateVerdict();
	});

	const ExpectedHash found = findChecksumFile(path);
	if (found.isValid()) {
		m_expected->setText(found.hex);
		m_expected->setCursorPosition(0);
		m_expectedSource = found.source;
	}

	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
	auto* lay = new QVBoxLayout(this);
	lay->setSpacing(8);
	lay->addLayout(grid);
	lay->addWidget(m_bar);
	lay->addSpacing(4);
	lay->addWidget(label);
	lay->addLayout(row);
	lay->addWidget(m_verdict);
	lay->addStretch(1);
	lay->addWidget(buttons);
	if (m_expected->text().isEmpty())
		m_expected->setFocus();
	else
		buttons->button(QDialogButtonBox::Close)->setFocus();

	updateVerdict();

	resize(720, sizeHint().height());

	connect(this, &HashDialog::progressChanged, m_bar, &QProgressBar::setValue, Qt::QueuedConnection);
	connect(&m_watcher, &QFutureWatcher<Result>::finished, this, [this] {
		m_result = m_watcher.result();
		m_bar->hide();
		QTimer::singleShot(0, this, [this] { resize(width(), sizeHint().height()); });
		for (int i = 0; i < HASH_COUNT; i++) {
			m_fields[i]->setPlaceholderText(QString());
			m_fields[i]->setText(m_result.hex.value(i));
			m_fields[i]->setCursorPosition(0);
			m_copy[i]->setEnabled(!m_result.hex.isEmpty());
		}
		updateVerdict();
	});
	m_watcher.setFuture(QtConcurrent::run([this, path]() -> Result {
		QFile f(path);
		if (!f.open(QIODevice::ReadOnly | QIODevice::Unbuffered))
			return { {}, f.errorString() };
		QCryptographicHash h[HASH_COUNT] = { QCryptographicHash(QCryptographicHash::Md5),
			QCryptographicHash(QCryptographicHash::Sha1), QCryptographicHash(QCryptographicHash::Sha256),
			QCryptographicHash(QCryptographicHash::Sha512) };
		QByteArray buf(4 * 1024 * 1024, '\0');
		const qint64 total = f.size();
		qint64 done = 0;
		int lastPct = -1;
		while (!m_cancel) {
			const qint64 n = f.read(buf.data(), buf.size());
			if (n < 0)
				return { {}, f.errorString() };
			if (n == 0)
				break;
			// The four hashes in parallel, as Rufus does with its threads
			const QByteArray v = QByteArray::fromRawData(buf.constData(), n);
			QList<QFuture<void>> fs;
			for (auto& hh : h)
				fs << QtConcurrent::run([&hh, v] { hh.addData(v); });
			for (auto& fu : fs)
				fu.waitForFinished();
			done += n;
			const int pct = total ? (int)(100 * done / total) : 100;
			if (pct != lastPct)
				emit progressChanged(lastPct = pct);
		}
		// Never the checksum of a part of the file: it would look valid
		if (!m_cancel && done != total)
			return { {}, tr("only %1 of %2 bytes could be read").arg(done).arg(total) };
		Result r;
		for (auto& hh : h)
			r.hex << QString::fromLatin1(hh.result().toHex());
		return r;
	}));
}

HashDialog::~HashDialog()
{
	m_cancel = true;
	m_watcher.waitForFinished();
}

void HashDialog::setVerdict(const char* tone, const QString& text)
{
	m_verdict->setText(text);
	m_verdict->setProperty("tone", QLatin1String(tone));
	// The style sheet selects on the property: evaluate it again
	m_verdict->style()->unpolish(m_verdict);
	m_verdict->style()->polish(m_verdict);
}

void HashDialog::updateVerdict()
{
	if (!m_result.error.isEmpty()) {
		setVerdict("error", tr("The image could not be read: %1").arg(m_result.error));
		return;
	}
	const QString text = m_expected->text().trimmed();
	if (text.isEmpty()) {
		setVerdict("", QString());
		return;
	}
	const ExpectedHash e = parseExpectedHash(text, m_fileName);
	if (!e.isValid()) {
		setVerdict("warning", tr("This is not an MD5, SHA-1, SHA-256 or SHA-512 checksum."));
		return;
	}
	const QString name = QLatin1String(hashName(e.type));
	const QString from = m_expectedSource.isEmpty() ? QString() : " " + tr("(from %1)").arg(m_expectedSource);
	if (m_result.hex.isEmpty())
		setVerdict("", tr("To be compared with the %1 of the image").arg(name) + from);
	else if (m_result.hex.value(e.type) == e.hex)
		setVerdict("success", tr("The %1 checksum matches").arg(name) + from);
	else
		setVerdict("error", tr("The %1 checksum does NOT match: this image is damaged, or not the one you expect").arg(name) + from);
}

}  // namespace isolx
