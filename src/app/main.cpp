/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "Desktop.h"
#include "LogDialog.h"
#include "MainWindow.h"
#include "Theme.h"

#include "core/DeviceManager.h"
#include "core/Localization.h"
#include "core/Log.h"
#include "core/Util.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QIcon>
#include <QLibraryInfo>
#include <QPointer>
#include <QSettings>
#include <QTimer>
#include <QTranslator>

#include <memory>

namespace {

isolx::LocFile g_loc;
bool g_locLoaded = false;
std::unique_ptr<isolx::LocTranslator> g_translator;
std::unique_ptr<QTranslator> g_qtTranslator;

// Install the translators for a rufus.loc language (and Qt's own strings: OK, Cancel...)
void applyLanguage(const QString& code)
{
	if (g_translator)
		QCoreApplication::removeTranslator(g_translator.get());
	if (g_qtTranslator)
		QCoreApplication::removeTranslator(g_qtTranslator.get());
	g_translator.reset();
	g_qtTranslator.reset();
	if (!g_locLoaded) {
		isolx::setUiLanguage(nullptr, QStringLiteral("en-US"));
		return;
	}
	isolx::setUiLanguage(&g_loc, code);
	g_translator = std::make_unique<isolx::LocTranslator>(&g_loc, code);
	QCoreApplication::installTranslator(g_translator.get());
	g_qtTranslator = std::make_unique<QTranslator>();
	const QLocale locale(QString(code).replace('-', '_'));
	if (g_qtTranslator->load(locale, "qtbase", "_", QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
		QCoreApplication::installTranslator(g_qtTranslator.get());
	const isolx::LocLanguage* l = g_loc.language(code);
	QGuiApplication::setLayoutDirection(l && l->rtl ? Qt::RightToLeft : Qt::LeftToRight);
	isolx::logInfo(QStringLiteral("Language: %1").arg(l ? l->name : code));
}

// The drives that can be written to, one per line
void listDevices()
{
	isolx::setLogSink([](const QString&) {});
	isolx::EnumerateOptions o;
	o.listUsbHdd = true;
	const auto devices = isolx::enumerateDevices(o);
	for (const isolx::DeviceInfo& d : devices) {
		QStringList notes;
		if (d.isHdd)
			notes << QStringLiteral("hard drive");
		if (d.isMounted())
			notes << QStringLiteral("mounted");
		if (d.readOnly)
			notes << QStringLiteral("write protected");
		printf("%s\t%s\t%s\t%s\t%s\n", qPrintable(d.devPath), qPrintable(isolx::formatSize(d.size, true)),
			qPrintable(d.description()), qPrintable(d.label), qPrintable(notes.join(", ")));
	}
	if (devices.isEmpty())
		fprintf(stderr, "No USB drive or memory card found\n");
}

// The options that need no window work without a display (scripts, ssh)
bool needsNoWindow(int argc, char** argv)
{
	for (int i = 1; i < argc; i++)
		for (const char* o : { "-h", "--help", "--help-all", "-v", "--version", "--list-devices" })
			if (qstrcmp(argv[i], o) == 0)
				return true;
	return false;
}

}  // namespace

int main(int argc, char** argv)
{
	QCoreApplication::setApplicationName("isoLX");
	QCoreApplication::setOrganizationName("isoLX");
	QCoreApplication::setApplicationVersion(ISOLX_VERSION);

	QCommandLineParser parser;
	parser.setApplicationDescription("Create bootable USB drives from ISO and disk images");
	parser.addHelpOption();
	parser.addVersionOption();
	QCommandLineOption listOpt("list-devices", "List the drives that can be written to, and exit.");
	QCommandLineOption isoOpt({ "i", "iso" }, "Select an image at startup.", "file");
	QCommandLineOption devOpt({ "d", "device" }, "Select a device at startup (e.g. /dev/sdb).", "device");
	QCommandLineOption logOpt({ "l", "log" }, "Open the log window at startup.");
	QCommandLineOption langOpt("lang", "Use this language (e.g. fr-FR) instead of the saved or system one.", "code");
	QCommandLineOption verboseOpt("verbose", "Verbose log, also printed to stderr.");
	QCommandLineOption newOpt("new-instance", "Open a new window, even when isoLX is already running.");
	parser.addOptions({ isoOpt, devOpt, listOpt, logOpt, langOpt, verboseOpt, newOpt });
	parser.addPositionalArgument("image", "Image to select (same as --iso).", "[image]");
	if (needsNoWindow(argc, argv)) {
		QCoreApplication core(argc, argv);
		parser.process(core);  // exits for --help and --version
		listDevices();
		return 0;
	}

	QApplication app(argc, argv);
	QApplication::setDesktopFileName("org.isolx.isoLX");
	parser.process(app);
	QString image = parser.value(isoOpt);
	if (image.isEmpty() && !parser.positionalArguments().isEmpty())
		image = parser.positionalArguments().first();
	if (!image.isEmpty())
		image = QFileInfo(image).absoluteFilePath();
	const QString shot = qEnvironmentVariable("ISOLX_SCREENSHOT");
	if (shot.isEmpty() && !parser.isSet(newOpt) && !parser.isSet(logOpt) && !parser.isSet(langOpt) && !parser.isSet(verboseOpt) &&
	    isolx::desktop::handOver(image, parser.value(devOpt)))
		return 0;
	isolx::theme::apply(app, isolx::theme::modeFromString(QSettings().value("theme").toString()));
	QApplication::setWindowIcon(isolx::theme::appIcon());

	isolx::setVerbose(parser.isSet(verboseOpt));

	// Translations: rufus.loc, in the saved language, else the one matching the system locale
	QString locErr;
	const QString locPath = isolx::findDataFile("loc/rufus.loc");
	g_locLoaded = !locPath.isEmpty() && g_loc.load(locPath, &locErr);
	if (!g_locLoaded)
		isolx::logInfo(QStringLiteral("Translations not available: %1").arg(locPath.isEmpty() ? "rufus.loc not found" : locErr));
	const QString ownLoc = isolx::findDataFile("loc/isolx.loc");
	if (g_locLoaded && (ownLoc.isEmpty() || !g_loc.merge(ownLoc, &locErr)))
		isolx::logInfo(QStringLiteral("The translations of isoLX's own strings are not available: %1").arg(ownLoc.isEmpty() ? "isolx.loc not found" : locErr));
	QString code = parser.value(langOpt);
	if (code.isEmpty())
		code = QSettings().value("language").toString();
	if (!g_locLoaded || !g_loc.language(code))
		code = g_locLoaded ? g_loc.match(QLocale::system()) : QStringLiteral("en-US");
	applyLanguage(code);

	// The window is rebuilt to change the language, keeping the selected image and device
	QPointer<isolx::MainWindow> w;
	std::function<void(const QString&, const QString&)> create = [&](const QString& img, const QString& dev) {
		auto* nw = new isolx::MainWindow;
		nw->setAttribute(Qt::WA_DeleteOnClose);
		QObject::connect(nw, &isolx::MainWindow::languageChangeRequested, nw, [&, nw](const QString& c) {
			QTimer::singleShot(0, [&, nw, c] {
				const QString keepImage = nw->currentImagePath(), keepDevice = nw->currentDevicePath();
				const QPoint pos = nw->pos();
				const bool logShown = nw->logDialog()->isVisible();
				const QString log = nw->logDialog()->text();
				// The old window goes first: closing it saves its settings, and its destructor
				// resets the log sink, that the new window then sets
				const bool quitOnClose = QGuiApplication::quitOnLastWindowClosed();
				QGuiApplication::setQuitOnLastWindowClosed(false);
				nw->setAttribute(Qt::WA_DeleteOnClose, false);
				nw->close();
				delete nw;
				applyLanguage(c);
				create(keepImage, keepDevice);
				w->move(pos);
				w->logDialog()->restore(log);
				if (logShown)
					w->logDialog()->show();
				QGuiApplication::setQuitOnLastWindowClosed(quitOnClose);
			});
		});
		nw->preselect(img, dev);
		nw->show();
		w = nw;
	};
	create(image, parser.value(devOpt));
	if (parser.isSet(logOpt))
		w->logDialog()->show();
	// Development aid: save a screenshot of the main window and quit
	if (shot.isEmpty())
		isolx::desktop::listenForImages(&app, [&w](const QString& img, const QString& dev) { return w && w->openRequest(img, dev); });
	if (shot.isEmpty())
		QTimer::singleShot(1500, &app, [&w] { w->checkUpdatesAtStartup(); });
	else {
		// ISOLX_SCREENSHOT_LANG=code: switch to that language first, as the language menu does
		const QString switchTo = qEnvironmentVariable("ISOLX_SCREENSHOT_LANG");
		if (!switchTo.isEmpty())
			QTimer::singleShot(1000, &app, [&w, switchTo] { emit w->languageChangeRequested(switchTo); });
		QTimer::singleShot(2500, &app, [&w, shot] {
			w->grab().save(shot);
			QApplication::quit();
		});
	}
	return app.exec();
}
