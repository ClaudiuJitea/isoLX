/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The isoLX look: a dark Ubuntu (Yaru) style theme with an orange accent, on top of Qt's
 * Fusion style, the same on every desktop,
 * and a set of line icons drawn in the theme colours.
 */
#pragma once

#include <QColor>
#include <QIcon>
#include <QString>

class QApplication;

namespace isolx::theme {

// Colours, for code that paints or needs to match the style sheet
inline const QColor kWindow{ 0x23, 0x23, 0x23 };
inline const QColor kSurface{ 0x2e, 0x2e, 0x2e };
inline const QColor kBorder{ 0x3f, 0x3f, 0x3f };
inline const QColor kText{ 0xef, 0xef, 0xef };
inline const QColor kTextMuted{ 0x9f, 0x9f, 0x9f };
inline const QColor kTextDisabled{ 0x68, 0x68, 0x68 };
inline const QColor kAccent{ 0xe9, 0x54, 0x20 };
inline const QColor kWarning{ 0xf5, 0xa5, 0x24 };
inline const QColor kError{ 0xef, 0x53, 0x50 };

// Style, palette, style sheet. Call once, after the QApplication is created.
void apply(QApplication& app);

// An icon of res/icons/ui (globe, info, settings, log, save, hash, chevron-right,
// chevron-down, alert): muted when normal, white on hover, dim when disabled.
// 'color' replaces the normal colour.
QIcon icon(const QString& name, const QColor& color = QColor());

// The isoLX application icon, in several sizes
QIcon appIcon();

}  // namespace isolx::theme
