/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "AboutDialog.h"
#include "Theme.h"

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QTextBrowser>
#include <QVBoxLayout>

namespace isolx {

AboutDialog::AboutDialog(QWidget* parent) : QDialog(parent)
{
	setWindowTitle(tr("About isoLX"));
	resize(560, 440);
	auto* icon = new QLabel(this);
	icon->setPixmap(theme::appIcon().pixmap(64, 64));
	icon->setAlignment(Qt::AlignTop);

	auto* text = new QTextBrowser(this);
	text->setOpenExternalLinks(true);
	text->setHtml(QStringLiteral(
		"<h2>isoLX %1</h2>"
		"<p>Create bootable USB drives from ISO and disk images, on Linux.</p>"
		"<p><a href=\"https://github.com/ClaudiuJitea/isoLX\">github.com/ClaudiuJitea/isoLX</a></p>"
		"<p>isoLX is a port to Linux and Qt6 of <b>Rufus</b>, "
		"<a href=\"https://github.com/pbatard/rufus\">github.com/pbatard/rufus</a>, "
		"by Pete Batard and the Rufus contributors. The decisions isoLX makes about "
		"partitions, file systems and boot loaders come from Rufus.</p>"
		"<p>This program is free software: you can redistribute it and/or modify it under "
		"the terms of the <a href=\"https://www.gnu.org/licenses/gpl-3.0.html\">GNU General "
		"Public License version 3</a>, or (at your option) any later version.</p>"
		"<h3>Includes</h3><ul>"
		"<li>libcdio (ISO9660 and UDF access), GPLv3, from the Rufus source tree</li>"
		"<li>UEFI:NTFS by Pete Batard, GPLv2+ and other licenses, see uefi-ntfs</li>"
		"</ul>"
		"<h3>Uses</h3><ul>"
		"<li>Qt %2 (LGPLv3)</li>"
		"<li>dosfstools, exfatprogs, ntfs-3g, e2fsprogs: file system creation</li>"
		"<li>polkit: privilege elevation</li>"
		"</ul>").arg(ISOLX_VERSION, qVersion()));

	auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok, this);
	connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);

	auto* top = new QHBoxLayout;
	top->addWidget(icon);
	top->addWidget(text, 1);
	auto* lay = new QVBoxLayout(this);
	lay->addLayout(top);
	lay->addWidget(buttons);
}

}  // namespace isolx
