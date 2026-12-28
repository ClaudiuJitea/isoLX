/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * What isoLX asks from the desktop over D-Bus: notifications, no suspend while a drive is
 * written, the progress on the dock icon, light or dark preference. All of it is optional:
 * nothing happens when a service is missing.
 */
#pragma once

#include <QObject>
#include <QString>
#include <QWidget>

#include <functional>

namespace isolx::desktop {

// org.freedesktop.Notifications. A click on the notification calls 'activated'.
void notify(QObject* context, const QString& title, const QString& text, bool error, const std::function<void()>& activated);

// Holds a systemd-logind lock against suspend, idle and shutdown while it exists
class SleepInhibitor {
public:
	SleepInhibitor() = default;
	~SleepInhibitor() { release(); }
	SleepInhibitor(const SleepInhibitor&) = delete;
	SleepInhibitor& operator=(const SleepInhibitor&) = delete;
	bool acquire(const QString& why);
	void release();
	bool isHeld() const { return m_fd >= 0; }

private:
	int m_fd = -1;
};

// com.canonical.Unity.LauncherEntry, that Ubuntu's dock, Dash to Dock and Plasma follow.
// fraction is 0..1, negative to remove the bar.
void setLauncherProgress(double fraction);

// One window for every image that is opened: the first isoLX owns org.isolx.isoLX on the session
// bus. handOver() gives an image and a drive to it, and is true when it took them. A window that
// is writing a drive does not: another one can then write a second drive.
bool handOver(const QString& image, const QString& device);
using OpenHandler = std::function<bool(const QString& image, const QString& device)>;
void listenForImages(QObject* parent, const OpenHandler& open);
// Raises a window, with the activation token the desktop gave to the program that asked for it
void activateWindow(QWidget* window, const QString& token);

enum class ColorScheme { Unknown, Dark, Light };
// org.freedesktop.appearance color-scheme of the desktop portal
ColorScheme portalColorScheme();
void onPortalColorSchemeChanged(QObject* context, const std::function<void()>& changed);

}  // namespace isolx::desktop
