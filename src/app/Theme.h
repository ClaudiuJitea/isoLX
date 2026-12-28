/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The isoLX look, on top of Qt's Fusion style: neutral greys with one orange accent, in a
 * light and a dark variant that follow the desktop (or the user's choice), and a set of
 * line icons drawn in the colours of the theme.
 */
#pragma once

#include <QColor>
#include <QIcon>
#include <QString>

class QApplication;

namespace isolx::theme {

enum class Mode { System, Light, Dark };
// The "theme" setting: "system" (default), "light" or "dark"
Mode modeFromString(const QString& s);
QString modeToString(Mode m);

// Style, palette, style sheet. Call once, after the QApplication is created.
void apply(QApplication& app, Mode mode);
void setMode(Mode mode);
bool isDark();

// What an icon says, which gives its colour
enum class Tone { Normal, Warning, Error, Success };
QColor toneColor(Tone tone);

// An icon of res/icons/ui (globe, info, settings, log, save, hash, chevron-right, copy...):
// muted when normal, stronger on hover, dim when disabled. It follows the theme when it changes.
QIcon icon(const QString& name, Tone tone = Tone::Normal);

// The isoLX application icon, in several sizes
QIcon appIcon();

}  // namespace isolx::theme
