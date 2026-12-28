/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * The D-Bus signals and calls that Desktop.cpp receives: Qt needs slots for them.
 */
#pragma once

#include <QDBusVariant>
#include <QObject>
#include <QString>

#include <functional>

namespace isolx::desktop {

class SignalRelay : public QObject {
	Q_OBJECT
public:
	using QObject::QObject;
	uint m_notification = 0;  // the last one shown
	std::function<void()> m_activated;
	std::function<void()> m_schemeChanged;

public slots:
	void onActionInvoked(uint id, const QString& action);
	void onSettingChanged(const QString& group, const QString& key, const QDBusVariant& value);
};

class InstanceService : public QObject {
	Q_OBJECT
	Q_CLASSINFO("D-Bus Interface", "org.isolx.isoLX")
public:
	using QObject::QObject;
	std::function<bool(const QString&, const QString&)> m_open;
	QString m_token;

public slots:
	Q_SCRIPTABLE bool Open(const QString& image, const QString& device, const QString& activationToken);
};

}  // namespace isolx::desktop
