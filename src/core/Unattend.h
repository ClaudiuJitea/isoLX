/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2022-2026 Pete Batard (Rufus wue.c: CreateUnattendXml; rufus.h: UNATTEND_* flags)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Windows User Experience: the unattend.xml answer file behind the "Customize
 * Windows installation?" dialog.
 */
#pragma once

#include "core/Types.h"

#include <QByteArray>
#include <QString>
#include <QStringList>

namespace isolx {

// Same values as Rufus, so that saved settings mean the same thing
constexpr int UNATTEND_SECUREBOOT_TPM_MINRAM = 0x00001;
constexpr int UNATTEND_NO_ONLINE_ACCOUNT = 0x00004;
constexpr int UNATTEND_NO_DATA_COLLECTION = 0x00008;
constexpr int UNATTEND_OFFLINE_INTERNAL_DRIVES = 0x00010;
constexpr int UNATTEND_DUPLICATE_LOCALE = 0x00020;
constexpr int UNATTEND_SET_USER = 0x00040;
constexpr int UNATTEND_DISABLE_BITLOCKER = 0x00080;
constexpr int UNATTEND_FORCE_S_MODE = 0x00100;
constexpr int UNATTEND_USE_MS2023_BOOTLOADERS = 0x00200;
constexpr int UNATTEND_APPLY_SKUSIPOLICY = 0x00400;
constexpr int UNATTEND_SILENT_INSTALL = 0x00800;
constexpr int UNATTEND_QOL_ENHANCEMENTS = 0x01000;
constexpr int UNATTEND_FULL_MASK = 0x01FFF;
constexpr int UNATTEND_DEFAULT_MASK = 0x016FF;       // values that are persisted
constexpr int UNATTEND_WINDOWS_TO_GO = 0x10000;
constexpr int UNATTEND_WINPE_SETUP_MASK = UNATTEND_SECUREBOOT_TPM_MINRAM | UNATTEND_SILENT_INSTALL;
constexpr int UNATTEND_SPECIALIZE_DEPLOYMENT_MASK = UNATTEND_NO_ONLINE_ACCOUNT | UNATTEND_QOL_ENHANCEMENTS;
constexpr int UNATTEND_OOBE_SHELL_SETUP_MASK = UNATTEND_NO_DATA_COLLECTION | UNATTEND_SET_USER |
	UNATTEND_DUPLICATE_LOCALE | UNATTEND_SILENT_INSTALL;
constexpr int UNATTEND_OOBE_INTERNATIONAL_MASK = UNATTEND_DUPLICATE_LOCALE;
constexpr int UNATTEND_OOBE_MASK = UNATTEND_OOBE_SHELL_SETUP_MASK | UNATTEND_OOBE_INTERNATIONAL_MASK |
	UNATTEND_DISABLE_BITLOCKER | UNATTEND_USE_MS2023_BOOTLOADERS | UNATTEND_APPLY_SKUSIPOLICY | UNATTEND_QOL_ENHANCEMENTS;
constexpr int UNATTEND_OFFLINE_SERVICING_MASK = UNATTEND_OFFLINE_INTERNAL_DRIVES | UNATTEND_FORCE_S_MODE;
constexpr int UNATTEND_DEFAULT_SELECTION_MASK = UNATTEND_SECUREBOOT_TPM_MINRAM | UNATTEND_NO_ONLINE_ACCOUNT |
	UNATTEND_OFFLINE_INTERNAL_DRIVES;

// The host's regional settings, in the form Windows setup expects
struct RegionalSettings {
	QString timeZone;          // Windows time zone id ("W. Europe Standard Time"), empty if unknown
	QString inputLocale;       // "fr-FR"
	QString systemLocale, userLocale, uiLanguage;
	QString uiLanguageFallback = QStringLiteral("en-US");
};
RegionalSettings hostRegionalSettings();

struct UnattendOptions {
	int flags = 0;
	int arch = 0;              // ARCH_X86_32 (1) ... ARCH_ARM_64 (4), as log2(hasEfi >> 1)
	int editionIndex = 1;      // silent install: /IMAGE/INDEX
	QString username;          // UNATTEND_SET_USER
	QString setupLanguage = QStringLiteral("en-US");  // boot.wim's UI language, for silent installs
	RegionalSettings regional; // UNATTEND_DUPLICATE_LOCALE
};

// Port of CreateUnattendXml(). Returns an empty array when no option applies.
// *log receives the lines Rufus prints ("• Bypass SB/TPM/RAM"...).
QByteArray createUnattendXml(const UnattendOptions& o, QStringList* log);

// Architecture of the image for unattend.xml, from its EFI bootloaders (0 if unknown)
int unattendArch(const ImageReport& img);

// Rufus's local account name rules: trimmed, not a reserved name, invalid characters
// replaced. Returns an empty string (and sets *warning) when the name can't be used.
QString sanitizeUsername(const QString& name, QString* warning);

}  // namespace isolx
