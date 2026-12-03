/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2022-2026 Pete Batard (Rufus wue.c: PopulateWindowsVersion, GetEditions, GetUILanguage)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The XML index of a WIM (install.wim, install.esd, boot.wim), read directly from
 * the WIM header so that the GUI does not need wimlib nor root to show editions.
 */
#pragma once

#include "core/Types.h"

#include <QByteArray>
#include <QList>

#include <functional>

namespace isolx {

// Reads bytes of the WIM file: (offset, length) -> data
using WimRead = std::function<bool(uint64_t offset, size_t len, QByteArray* out)>;

// The XML index of a WIM, as UTF-16LE (wimlib_get_xml_data)
bool readWimXml(const WimRead& read, QByteArray* xmlUtf16, QString* error);
// Parse an XML index (UTF-16LE with or without BOM, or UTF-8)
bool parseWimXml(const QByteArray& xml, QList<WimImage>* images);
// PopulateWindowsVersionFromXml(): Rufus's version mapping (6.1 -> 7, 10.0 build > 20000 -> 11...)
WinVersion windowsVersion(const WimImage& image);

}  // namespace isolx
