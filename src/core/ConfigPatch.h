/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2025 Pete Batard (Rufus iso.c: check_iso_props, fix_config;
 *                                    parser.c: replace_in_token_data)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Workarounds applied to the boot loader configuration files of Linux images while
 * they are copied: persistence kernel options, ISO label -> USB label, and so on.
 */
#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>

namespace isolx {

// What kind of configuration file a path is (Rufus EXTRACT_PROPS)
struct ConfigProps {
	bool isCfg = false;          // *.cfg, or a Syslinux config name
	bool isConf = false;         // archiso /loader/entries/*.conf
	bool isSyslinuxCfg = false;  // isolinux.cfg, syslinux.cfg, extlinux.conf, txt.cfg, live.cfg
	bool isGrubCfg = false;      // grub.cfg, loopback.cfg
	bool isMenuCfg = false;      // menu.cfg
	bool needsFix() const { return isCfg || isConf; }
};
// dir is "" for the root or "/boot/grub"; name is the file name
ConfigProps configProps(const QString& dir, const QString& name);

struct ConfigFixContext {
	bool persistence = false;    // a persistence partition is created
	QString isoLabel;            // the image's volume label
	QString usbLabel;            // the label the target file system really got
	bool rh8Derivative = false;  // Red Hat 8+ derivative, not netinst: inst.stage2 -> inst.repo
};

// Port of replace_in_token_data(): on lines that start with 'token' (case insensitive,
// after blanks, and followed by a blank), replace up to 4 occurrences of 'src' with
// 'rep'. When something is replaced, CRs are removed from the whole file (dos2unix).
// Handles UTF-8/ANSI and UTF-16LE (with BOM) data. Returns true if 'data' changed.
bool replaceInTokenData(QByteArray* data, const QString& token, const QString& src, const QString& rep);

// Port of fix_config(). Returns true if 'data' changed; *log gets Rufus's messages.
bool fixConfig(QByteArray* data, const ConfigProps& props, const ConfigFixContext& ctx, QStringList* log);

// Red Hat 8+ derivatives, by ISO label (Rufus redhat8_derivative[])
bool isRedHat8Derivative(const QString& isoLabel);

}  // namespace isolx
