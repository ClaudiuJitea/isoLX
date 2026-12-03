/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <QDialog>

namespace isolx {

class AboutDialog : public QDialog {
	Q_OBJECT
public:
	explicit AboutDialog(QWidget* parent = nullptr);
};

}  // namespace isolx
