/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2012-2025 Pete Batard (Rufus IDD_UPDATE_POLICY, cheat mode settings)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "SettingsDialog.h"

#include "Theme.h"
#include "UpdateChecker.h"

#include "core/BootFiles.h"
#include "core/Localization.h"
#include "core/Util.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDirIterator>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

namespace isolx {

SettingsDialog::SettingsDialog(UpdateChecker* updates, QWidget* parent) : QDialog(parent), m_updates(updates)
{
	setWindowTitle(tr("Settings"));
	QSettings s;
	auto* v = new QVBoxLayout(this);

	auto* general = new QGroupBox(tr("General"));
	auto* gf = new QFormLayout(general);
	m_language = new QComboBox;
	m_language->addItem(tr("System default"), QString());
	if (const LocFile* loc = uiLocFile())
		for (const LocLanguage& l : loc->languages())
			m_language->addItem(l.name, l.code);
	m_language->setCurrentIndex(qMax(0, m_language->findData(s.value("language").toString())));
	gf->addRow(lmsg(138, "Language"), m_language);
	m_theme = new QComboBox;
	m_theme->addItem(tr("System default"), theme::modeToString(theme::Mode::System));
	m_theme->addItem(tr("Light"), theme::modeToString(theme::Mode::Light));
	m_theme->addItem(tr("Dark"), theme::modeToString(theme::Mode::Dark));
	m_theme->setCurrentIndex(m_theme->findData(theme::modeToString(theme::modeFromString(s.value("theme").toString()))));
	gf->addRow(tr("Appearance"), m_theme);
	m_notify = new QCheckBox(tr("Show a notification when an operation ends"));
	m_notify->setToolTip(tr("Only when the isoLX window is not the active one"));
	m_notify->setChecked(s.value("notifications", true).toBool());
	gf->addRow(m_notify);
	m_eject = new QCheckBox(tr("Eject the drive when it is ready"));
	m_eject->setToolTip(tr("The drive can then be unplugged. Plug it in again to use it on this computer."));
	m_eject->setChecked(s.value("ejectWhenDone", false).toBool());
	gf->addRow(m_eject);
	v->addWidget(general);

	// Rufus's update policy dialog
	auto* upd = new QGroupBox(tr("Update policy and settings"));
	auto* uf = new QFormLayout(upd);
	m_frequency = new QComboBox;
	m_frequency->addItem(lmsg(13, "Disabled"), (int)UPDATE_DISABLED);
	m_frequency->addItem(lmsg(14, "Daily"), (int)UPDATE_DAILY);
	m_frequency->addItem(lmsg(15, "Weekly"), (int)UPDATE_WEEKLY);
	m_frequency->addItem(lmsg(16, "Monthly"), (int)UPDATE_MONTHLY);
	const int interval = s.value("updateInterval", (int)UPDATE_DISABLED).toInt();
	int idx = m_frequency->findData(interval);
	if (idx < 0) {
		m_frequency->addItem(lmsg(17, "Custom"), interval);
		idx = m_frequency->count() - 1;
	}
	m_frequency->setCurrentIndex(idx);
	m_updateUrl = new QLineEdit(s.value("updateUrl").toString());
	m_updateUrl->setPlaceholderText(defaultUpdateUrl().isEmpty() ? tr("(none)") : defaultUpdateUrl());
	m_updateUrl->setToolTip(tr("The version file to read (\"version = x.y.z\", \"download_url = ...\"). "
	                           "isoLX only shows the new version: it never downloads or installs it."));
	auto* checkNow = new QPushButton(tr("Check Now"));
	checkNow->setAutoDefault(false);
	auto* freqRow = new QHBoxLayout;
	freqRow->addWidget(m_frequency, 1);
	freqRow->addWidget(checkNow);
	uf->addRow(tr("Check for updates"), freqRow);
	uf->addRow(tr("Version file URL"), m_updateUrl);
	auto syncUpdates = [this, checkNow] {
		const bool hasUrl = !m_updateUrl->text().trimmed().isEmpty() || !defaultUpdateUrl().isEmpty();
		m_frequency->setEnabled(hasUrl);
		checkNow->setEnabled(hasUrl);
	};
	syncUpdates();
	connect(m_updateUrl, &QLineEdit::textChanged, this, syncUpdates);
	connect(checkNow, &QPushButton::clicked, this, [this] {
		// The URL being typed. It is only saved with OK.
		m_updates->checkNow(this, m_updateUrl->text().trimmed());
	});
	v->addWidget(upd);

	// The options Rufus keeps behind shortcuts (Alt+A, Alt+B) and expert mode
	auto* adv = new QGroupBox(tr("Advanced"));
	auto* av = new QVBoxLayout(adv);
	m_customMbr = new QCheckBox(tr("Use the isoLX MBR (Alt+A): lets the boot menu fall back to the next disk"));
	m_customMbr->setChecked(!s.value("disableCustomMbr", false).toBool());
	m_fakes = new QCheckBox(lmsg(256, "Fake drive detection") + " (Alt+B)");
	m_fakes->setChecked(!s.value("disableFakeDrivesCheck", false).toBool());
	m_dualBoot = new QCheckBox(lmsg(266, "Dual UEFI/BIOS mode") + " (Alt+E)");
	m_dualBoot->setToolTip(tr("Windows images on an MBR drive: offer a target that boots with both BIOS and UEFI"));
	m_dualBoot->setChecked(s.value("dualUefiBios", false).toBool());
	m_expert = new QCheckBox(tr("Expert mode: offer every Windows customization, also when it may not apply"));
	m_expert->setChecked(s.value("expertMode", false).toBool());
	av->addWidget(m_customMbr);
	av->addWidget(m_fakes);
	av->addWidget(m_dualBoot);
	av->addWidget(m_expert);
	v->addWidget(adv);

	// Downloaded boot files (Syslinux, GRUB...)
	auto* cache = new QGroupBox(tr("Downloaded files"));
	auto* cl = new QHBoxLayout(cache);
	auto* clear = new QPushButton(tr("Delete"));
	m_cacheSize = new QLabel;
	m_cacheSize->setTextInteractionFlags(Qt::TextSelectableByMouse);
	m_cacheSize->setWordWrap(true);
	m_deleteCache = clear;
	cl->addWidget(m_cacheSize, 1);
	cl->addWidget(clear);
	clear->setAutoDefault(false);
	connect(clear, &QPushButton::clicked, this, [this] {
		if (QMessageBox::question(this, tr("Downloaded files"), tr("Delete the downloaded boot files? They are "
		                          "downloaded again when an image needs them.")) != QMessageBox::Yes)
			return;
		QDir(bootFilesCacheDir()).removeRecursively();
		updateCacheSize();
	});
	updateCacheSize();
	v->addWidget(cache);

	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
	// Rufus Alt+R: delete the application settings
	auto* reset = buttons->addButton(tr("Reset all settings"), QDialogButtonBox::ResetRole);
	connect(reset, &QPushButton::clicked, this, [this] {
		if (QMessageBox::question(this, tr("Reset all settings"),
		                          tr("Delete all isoLX settings and return to the defaults?")) != QMessageBox::Yes)
			return;
		m_reset = true;
		accept();
	});
	connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
	v->addWidget(buttons);
}

void SettingsDialog::updateCacheSize()
{
	const QString dir = bootFilesCacheDir();
	quint64 total = 0;
	QDirIterator it(dir, QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
	while (it.hasNext()) {
		it.next();
		total += (quint64)it.fileInfo().size();
	}
	m_cacheSize->setText(QStringLiteral("%1\n%2").arg(dir, formatSize(total)));
	m_deleteCache->setEnabled(total > 0);
}

QString SettingsDialog::save()
{
	QSettings s;
	if (m_reset) {
		s.clear();
		return {};
	}
	const QString oldLang = s.value("language").toString();
	const QString lang = m_language->currentData().toString();
	if (lang.isEmpty())
		s.remove("language");
	else
		s.setValue("language", lang);
	s.setValue("theme", m_theme->currentData().toString());
	s.setValue("notifications", m_notify->isChecked());
	s.setValue("ejectWhenDone", m_eject->isChecked());
	s.setValue("dualUefiBios", m_dualBoot->isChecked());
	s.setValue("updateInterval", m_frequency->currentData().toInt());
	const QString url = m_updateUrl->text().trimmed();
	if (url.isEmpty())
		s.remove("updateUrl");
	else
		s.setValue("updateUrl", url);
	s.setValue("disableCustomMbr", !m_customMbr->isChecked());
	s.setValue("disableFakeDrivesCheck", !m_fakes->isChecked());
	s.setValue("expertMode", m_expert->isChecked());
	if (lang == oldLang)
		return {};
	// "System default": the language matching the locale
	if (lang.isEmpty())
		return uiLocFile() ? uiLocFile()->match(QLocale::system()) : QStringLiteral("en-US");
	return lang;
}

}  // namespace isolx
