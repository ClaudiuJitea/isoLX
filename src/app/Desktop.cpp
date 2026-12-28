/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "Desktop.h"
#include "DesktopSignals.h"

#include "core/Log.h"

#include <QApplication>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusPendingCallWatcher>
#include <QDBusPendingReply>
#include <QDBusReply>
#include <QDBusUnixFileDescriptor>
#include <QDBusVariant>
#include <QVariantMap>

#include <fcntl.h>
#include <unistd.h>

namespace isolx::desktop {

namespace {

constexpr const char* kAppId = "org.isolx.isoLX";
constexpr const char* kAppPath = "/org/isolx/isoLX";
constexpr const char* kNotifyService = "org.freedesktop.Notifications";
constexpr const char* kNotifyPath = "/org/freedesktop/Notifications";
constexpr const char* kPortalService = "org.freedesktop.portal.Desktop";
constexpr const char* kPortalPath = "/org/freedesktop/portal/desktop";
constexpr const char* kPortalSettings = "org.freedesktop.portal.Settings";
constexpr const char* kAppearance = "org.freedesktop.appearance";
constexpr const char* kColorScheme = "color-scheme";

}  // namespace

void SignalRelay::onActionInvoked(uint id, const QString&)
{
	if (id != 0 && id == m_notification && m_activated)
		m_activated();
}

void SignalRelay::onSettingChanged(const QString& group, const QString& key, const QDBusVariant&)
{
	if (group == kAppearance && key == kColorScheme && m_schemeChanged)
		m_schemeChanged();
}

void notify(QObject* context, const QString& title, const QString& text, bool error, const std::function<void()>& activated)
{
	QDBusConnection bus = QDBusConnection::sessionBus();
	if (!bus.isConnected())
		return;
	// One relay per window: a new notification replaces the previous one
	auto* relay = context->findChild<SignalRelay*>(QStringLiteral("notifications"));
	if (!relay) {
		relay = new SignalRelay(context);
		relay->setObjectName("notifications");
		bus.connect(kNotifyService, kNotifyPath, kNotifyService, "ActionInvoked", relay, SLOT(onActionInvoked(uint, QString)));
	}
	relay->m_activated = activated;
	QDBusMessage m = QDBusMessage::createMethodCall(kNotifyService, kNotifyPath, kNotifyService, "Notify");
	const QVariantMap hints{ { "desktop-entry", kAppId }, { "urgency", QVariant::fromValue<uchar>(error ? 2 : 1) } };
	m << QStringLiteral("isoLX") << relay->m_notification << QStringLiteral("isolx") << title << text.toHtmlEscaped()
	  << QStringList{ "default", QObject::tr("Show") } << hints << -1;
	auto* w = new QDBusPendingCallWatcher(bus.asyncCall(m), relay);
	QObject::connect(w, &QDBusPendingCallWatcher::finished, relay, [relay](QDBusPendingCallWatcher* call) {
		const QDBusPendingReply<uint> reply = *call;
		if (reply.isValid())
			relay->m_notification = reply.value();
		call->deleteLater();
	});
}

bool SleepInhibitor::acquire(const QString& why)
{
	release();
	QDBusConnection bus = QDBusConnection::systemBus();
	if (!bus.isConnected())
		return false;
	QDBusMessage m = QDBusMessage::createMethodCall("org.freedesktop.login1", "/org/freedesktop/login1",
		"org.freedesktop.login1.Manager", "Inhibit");
	m << QStringLiteral("shutdown:sleep:idle") << QStringLiteral("isoLX") << why << QStringLiteral("block");
	const QDBusReply<QDBusUnixFileDescriptor> reply = bus.call(m, QDBus::Block, 2000);
	if (!reply.isValid()) {
		logInfo(QStringLiteral("Suspend can't be prevented during the operation: %1").arg(reply.error().message()));
		return false;
	}
	// The lock lasts as long as a copy of the descriptor is open
	m_fd = fcntl(reply.value().fileDescriptor(), F_DUPFD_CLOEXEC, 0);
	return m_fd >= 0;
}

void SleepInhibitor::release()
{
	if (m_fd >= 0)
		::close(m_fd);
	m_fd = -1;
}

void setLauncherProgress(double fraction)
{
	QDBusConnection bus = QDBusConnection::sessionBus();
	if (!bus.isConnected())
		return;
	QDBusMessage m = QDBusMessage::createSignal(kAppPath, "com.canonical.Unity.LauncherEntry", "Update");
	m << QStringLiteral("application://%1.desktop").arg(kAppId)
	  << QVariantMap{ { "progress", qBound(0.0, fraction, 1.0) }, { "progress-visible", fraction >= 0 } };
	bus.send(m);
}

bool InstanceService::Open(const QString& image, const QString& device, const QString& activationToken)
{
	m_token = activationToken;
	return m_open && m_open(image, device);
}

bool handOver(const QString& image, const QString& device)
{
	QDBusConnection bus = QDBusConnection::sessionBus();
	if (!bus.isConnected() || !bus.interface()->isServiceRegistered(kAppId))
		return false;
	QDBusMessage m = QDBusMessage::createMethodCall(kAppId, kAppPath, kAppId, "Open");
	m.setAutoStartService(false);
	QString token = qEnvironmentVariable("XDG_ACTIVATION_TOKEN");
	if (token.isEmpty())
		token = qEnvironmentVariable("DESKTOP_STARTUP_ID");
	m << image << device << token;
	const QDBusReply<bool> reply = bus.call(m, QDBus::Block, 3000);  // a window that hangs is not waited for
	return reply.isValid() && reply.value();
}

void listenForImages(QObject* parent, const OpenHandler& open)
{
	QDBusConnection bus = QDBusConnection::sessionBus();
	if (!bus.isConnected())
		return;
	auto* s = new InstanceService(parent);
	s->m_open = [s, open](const QString& image, const QString& device) {
		if (!open(image, device))
			return false;
		for (QWidget* w : QApplication::topLevelWidgets())
			if (w->isVisible() && w->inherits("isolx::MainWindow"))
				activateWindow(w, s->m_token);
		return true;
	};
	bus.registerObject(kAppPath, s, QDBusConnection::ExportScriptableSlots);
	// Another window may own the name: this one takes over when that one is closed
	bus.interface()->registerService(kAppId, QDBusConnectionInterface::QueueService, QDBusConnectionInterface::DontAllowReplacement);
}

void activateWindow(QWidget* window, const QString& token)
{
	if (!token.isEmpty())
		qputenv("XDG_ACTIVATION_TOKEN", token.toUtf8());  // Qt's Wayland plugin reads it from there
	window->setWindowState(window->windowState() & ~Qt::WindowMinimized);
	window->show();
	window->raise();
	window->activateWindow();
}

ColorScheme portalColorScheme()
{
	QDBusConnection bus = QDBusConnection::sessionBus();
	if (!bus.isConnected())
		return ColorScheme::Unknown;
	QDBusMessage m = QDBusMessage::createMethodCall(kPortalService, kPortalPath, kPortalSettings, "Read");
	m << QString(kAppearance) << QString(kColorScheme);
	const QDBusMessage reply = bus.call(m, QDBus::Block, 500);
	if (reply.type() != QDBusMessage::ReplyMessage || reply.arguments().isEmpty())
		return ColorScheme::Unknown;
	// Read() returns a variant inside of a variant
	QVariant v = reply.arguments().constFirst();
	while (v.canConvert<QDBusVariant>())
		v = v.value<QDBusVariant>().variant();
	// 0: no preference, which is the light look of a desktop; 1: dark; 2: light
	return v.toUInt() == 1 ? ColorScheme::Dark : ColorScheme::Light;
}

void onPortalColorSchemeChanged(QObject* context, const std::function<void()>& changed)
{
	QDBusConnection bus = QDBusConnection::sessionBus();
	if (!bus.isConnected())
		return;
	auto* relay = new SignalRelay(context);
	relay->m_schemeChanged = changed;
	bus.connect(kPortalService, kPortalPath, kPortalSettings, "SettingChanged", relay,
		SLOT(onSettingChanged(QString, QString, QDBusVariant)));
}

}  // namespace isolx::desktop
