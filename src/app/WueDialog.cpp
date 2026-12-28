/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2012-2026 Pete Batard (Rufus rufus.c BootCheck, stdlg.c SelectionDialog)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WueDialog.h"
#include "Theme.h"

#include "core/Localization.h"
#include "core/Unattend.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QStyle>
#include <QVBoxLayout>

namespace isolx {

WueDialog::WueDialog(const ImageReport& img, bool windowsToGo, int mask, bool expertMode, const QString& username, int editionIndex,
                     QWidget* parent)
	: QDialog(parent)
{
	setWindowTitle(tr("Windows User Experience"));
	auto* v = new QVBoxLayout(this);
	auto heading = [v](const QString& text) {
		auto* l = new QLabel(text);
		QFont f = l->font();
		f.setBold(true);
		l->setFont(f);
		v->addWidget(l);
		return l;
	};
	if (windowsToGo) {
		// Rufus asks for the edition in a dialog of its own, when there is more than one
		QLabel* l = heading(lmsg(292, "Please select the version of Windows you want to install:"));
		m_edition = new QComboBox;
		for (const WimImage& im : img.wimImages)
			m_edition->addItem(im.label(), im.index);
		m_edition->setCurrentIndex(qBound(0, editionIndex, m_edition->count() - 1));
		l->setBuddy(m_edition);
		v->addWidget(m_edition);
		v->addSpacing(8);
	}
	heading(tr("Customize Windows installation?"));
	m_list = new QVBoxLayout;
	m_list->setSpacing(4);
	v->addLayout(m_list);

	const bool win11 = img.isWindows11();
	if (windowsToGo)
		addOption(UNATTEND_OFFLINE_INTERNAL_DRIVES, tr("Prevent Windows To Go from accessing internal disks"),
			tr("Keeps the disks of the computer offline while it runs from the drive, so that they can't be changed by accident."));
	else if (win11)
		addOption(UNATTEND_SECUREBOOT_TPM_MINRAM, tr("Remove requirement for 4GB+ RAM, Secure Boot and TPM 2.0"),
			tr("It is safe to leave this option enabled even if you have a TPM or more RAM, as this option only bypasses "
			   "the setup requirements and does not actually prevent Windows from using all the hardware available."));
	if (img.winVersion.build >= 22500)
		addOption(UNATTEND_NO_ONLINE_ACCOUNT, tr("Remove requirement for an online Microsoft account"),
			tr("For this option to work, network/Internet MUST be disconnected during installation!"));
	m_user = new QLineEdit(username);
	m_user->setMaxLength(127);
	m_user->setMinimumWidth(140);
	addOption(UNATTEND_SET_USER, tr("Create a local account with username:"),
		tr("Automatically create a local account with the specified user name, using an empty password that will "
		   "need to be changed on next logon."), m_user);
	m_userHint = new QLabel;
	m_userHint->setWordWrap(true);
	m_userHint->setTextFormat(Qt::PlainText);
	m_userHint->setContentsMargins(26, 0, 0, 4);
	m_userHint->hide();
	m_list->addWidget(m_userHint);
	addOption(UNATTEND_DUPLICATE_LOCALE, tr("Set regional options to the same values as this user's"),
		tr("Duplicate the regional settings from this PC (keyboard, timezone, currency), instead of prompting the user."));
	addOption(UNATTEND_NO_DATA_COLLECTION, tr("Disable data collection (Skip privacy questions)"),
		tr("Automatically answer 'no' to the Windows setup questions relating to the sharing of data with Microsoft, "
		   "instead of prompting the user."));
	if (win11) {
		// The silent install needs to know which edition to install (GetEditions)
		if (!windowsToGo && !img.wimImages.isEmpty()) {
			m_edition = new QComboBox;
			for (const WimImage& im : img.wimImages)
				m_edition->addItem(im.label(), im.index);
			m_edition->setCurrentIndex(qBound(0, editionIndex, m_edition->count() - 1));
			addOption(UNATTEND_SILENT_INSTALL, QString(tr("⚠SILENTLY⚠ erase disk and install:")).remove(QChar(0x26A0)),
				tr("If you use this option, please make sure to disconnect every disk from the target PC, except the one "
				   "you want to install Windows on, as well as not leave the media plugged into any PC you don't want to erase."),
				m_edition);
			m_silentRow = box(UNATTEND_SILENT_INSTALL)->parentWidget();
		}
		if (!windowsToGo)
			addOption(UNATTEND_DISABLE_BITLOCKER, tr("Disable BitLocker automatic device encryption"),
			tr("Don't encrypt the system disk, unless explicitly requested by the user."));
		addOption(UNATTEND_QOL_ENHANCEMENTS, tr("QoL improvements (Don't force Copilot, OneDrive, Outlook, Fast Startup, etc.)"),
			tr("\"Quality of Life\" enhancements: Disable most of the unwanted features Microsoft is trying to force onto end users."));
		if (img.winVersion.build >= 26200) {
			addOption(UNATTEND_USE_MS2023_BOOTLOADERS, tr("Use 'Windows CA 2023' signed bootloaders (Requires a compatible target PC)"),
				tr("Use this option if the system you plan to install Windows on is using fully up-to-date Secure Boot "
				   "certificates. If needed, you can look into using 'Mosby' to update your system."));
			if (!windowsToGo)
				addOption(UNATTEND_APPLY_SKUSIPOLICY, tr("Apply SkuSiPolicy.p7b on installation (See KB5042562)"),
				tr("Use this option if you want to revoke additional potentially unsafe Windows bootloaders, but with the "
				   "potential of also preventing standard Windows media from booting."));
		}
	}
	if (expertMode)
		addOption(UNATTEND_FORCE_S_MODE, tr("Restrict Windows to S-Mode (INCOMPATIBLE with online account bypass)"),
			tr("Use this option only if you know what S-Mode is and understand that your system may be locked into "
			   "S-Mode even after you completely erase and reinstall Windows."));

	for (const Option& o : m_options)
		o.box->setChecked(mask & o.flag);
	for (int flag : { UNATTEND_SET_USER, UNATTEND_DUPLICATE_LOCALE, UNATTEND_NO_DATA_COLLECTION })
		connect(box(flag), &QCheckBox::toggled, this, &WueDialog::updateSilentVisibility);
	connect(box(UNATTEND_SET_USER), &QCheckBox::toggled, m_user, &QWidget::setEnabled);
	m_user->setEnabled(box(UNATTEND_SET_USER)->isChecked());

	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
	connect(buttons, &QDialogButtonBox::accepted, this, &WueDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, this, &WueDialog::reject);
	v->addWidget(buttons);
	setSizeGripEnabled(false);
	m_ok = buttons->button(QDialogButtonBox::Ok);
	connect(m_user, &QLineEdit::textChanged, this, &WueDialog::checkUsername);
	connect(box(UNATTEND_SET_USER), &QCheckBox::toggled, this, &WueDialog::checkUsername);
	checkUsername();
	updateSilentVisibility();
}

void WueDialog::addOption(int flag, const QString& text, const QString& tip, QWidget* extra)
{
	auto* row = new QWidget;
	auto* h = new QHBoxLayout(row);
	h->setContentsMargins(0, 0, 0, 0);
	auto* cb = new QCheckBox(text);
	cb->setToolTip(tip);
	h->addWidget(cb);
	if (extra) {
		extra->setToolTip(tip);
		h->addWidget(extra, 1);
	} else {
		h->addStretch(1);
	}
	m_list->addWidget(row);
	m_options.append({ flag, cb });
	m_offered |= flag;
}

QCheckBox* WueDialog::box(int flag) const
{
	for (const Option& o : m_options)
		if (o.flag == flag)
			return o.box;
	return nullptr;
}

// The silent option is only shown when the local account, regional and privacy options are all set
void WueDialog::updateSilentVisibility()
{
	if (!m_silentRow)
		return;
	const bool show = box(UNATTEND_SET_USER)->isChecked() && box(UNATTEND_DUPLICATE_LOCALE)->isChecked() &&
		box(UNATTEND_NO_DATA_COLLECTION)->isChecked();
	m_silentRow->setVisible(show);
	adjustSize();
}

// Says what createUnattendXml() would do with the name, before it does it
void WueDialog::checkUsername()
{
	const bool wanted = box(UNATTEND_SET_USER)->isChecked();
	QString warning, text;
	const QString name = sanitizeUsername(m_user->text(), &warning);
	if (wanted && name.isEmpty())
		text = m_user->text().trimmed().isEmpty() ? tr("Enter a user name")
		                                          : tr("Windows does not allow this user name");
	else if (wanted && !warning.isEmpty())
		text = tr("The account will be named '%1'").arg(name);
	m_ok->setEnabled(!wanted || !name.isEmpty());
	m_userHint->setProperty("tone", name.isEmpty() ? "error" : "warning");
	m_userHint->style()->unpolish(m_userHint);
	m_userHint->style()->polish(m_userHint);
	m_userHint->setText(text);
	m_userHint->setVisible(!text.isEmpty());
}

QString WueDialog::username() const
{
	return m_user ? m_user->text() : QString();
}

int WueDialog::editionIndex() const
{
	return m_edition ? m_edition->currentData().toInt() : 1;
}

int WueDialog::editionRow() const
{
	return m_edition ? m_edition->currentIndex() : 0;
}

bool WueDialog::confirmSilent()
{
	QDialog d(this);
	d.setWindowTitle(QStringLiteral("isoLX"));
	auto* v = new QVBoxLayout(&d);
	auto* top = new QHBoxLayout;
	auto* icon = new QLabel;
	icon->setPixmap(theme::icon("alert", theme::Tone::Warning).pixmap(28, 28));
	icon->setAlignment(Qt::AlignTop);
	top->addWidget(icon);
	auto* text = new QLabel(tr("You have selected to use the \"silent\" Windows installation option.\n\n"
		"This is an advanced option, reserved for people who want to create media that does not prompt the user "
		"during Windows installation and therefore UNCONDITIONALLY ERASES the first detected disk on the target "
		"system. If you are not careful, using this option can result in IRREVERSIBLE DATA LOSS!\n\n"
		"You MUST read and accept all of the following propositions to proceed:"));
	text->setWordWrap(true);
	text->setMinimumWidth(460);
	top->addWidget(text, 1);
	v->addLayout(top);
	QList<QCheckBox*> boxes;
	for (const QString& s : { tr("I WILL ensure that all disks, except the one I want to install Windows on, are disconnected."),
	                          tr("I WILL ensure that I don't leave this media plugged on a PC I do not plan to erase."),
	                          tr("I AGREE that any data loss resulting from the use of this option lies entirely with me.") }) {
		auto* cb = new QCheckBox(s);
		boxes << cb;
		v->addWidget(cb);
	}
	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
	QPushButton* ok = buttons->button(QDialogButtonBox::Ok);
	ok->setEnabled(false);
	for (QCheckBox* cb : boxes) {
		connect(cb, &QCheckBox::toggled, &d, [boxes, ok]() {
			bool all = true;
			for (QCheckBox* b : boxes)
				all = all && b->isChecked();
			ok->setEnabled(all);
		});
	}
	connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
	v->addWidget(buttons);
	return d.exec() == QDialog::Accepted;
}

void WueDialog::accept()
{
	QCheckBox* silent = box(UNATTEND_SILENT_INSTALL);
	const bool silentChosen = silent && m_silentRow && !m_silentRow->isHidden() && silent->isChecked();
	// A big scary warning for the silent install; declining returns to the options
	if (silentChosen && !confirmSilent())
		return;
	m_flags = 0;
	for (const Option& o : m_options) {
		if (!o.box->isChecked())
			continue;
		if (o.flag == UNATTEND_SILENT_INSTALL && !silentChosen)
			continue;
		m_flags |= o.flag;
	}
	QDialog::accept();
}

}  // namespace isolx
