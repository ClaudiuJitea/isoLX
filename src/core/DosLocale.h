/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2024 Pete Batard (Rufus dos_locale.c)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * FreeDOS keyboard and codepage setup (port of SetDOSLocale). Rufus maps the
 * Windows keyboard layout ID; isoLX maps the XKB layout and the locale language.
 */
#pragma once

#include <QString>

namespace isolx {

struct DosLocale {
	QString keyboard = "us";  // FreeDOS KEYB code
	int codepage = 437;
};

// DOS keyboard code for an XKB layout ("de", "gb", "ch(fr)"...), empty if none fits
QString dosKeyboardFromXkb(const QString& layout, const QString& variant = QString());
// OEM codepage for a language ("fr", "pl_PL.UTF-8"...), 437 for English or unknown
int dosCodepageFromLanguage(const QString& lang);
// The current session's layout and language (setxkbmap/localectl, /etc/default/keyboard, LANG)
DosLocale detectDosLocale();

// The CONFIG.SYS and AUTOEXEC.BAT contents for FreeDOS (port of SetDOSLocale(path, TRUE)).
// configSys is empty when not needed (US keyboard and codepage 437).
bool makeDosLocaleFiles(const DosLocale& in, QByteArray* configSys, QByteArray* autoexecBat, QString* logText);

}  // namespace isolx
