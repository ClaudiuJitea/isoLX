/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "LogDialog.h"
#include "MainWindow.h"
#include "Theme.h"

#include "core/Localization.h"
#include "core/Log.h"
#include "core/Util.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QFileInfo>
#include <QIcon>
#include <QLibraryInfo>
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

}  // namespace

int main(int argc, char** argv)
{
	QApplication app(argc, argv);
	isolx::theme::apply(app);
	QApplication::setApplicationName("isoLX");
	QApplication::setOrganizationName("isoLX");
	QApplication::setApplicationVersion(ISOLX_VERSION);
	QApplication::setDesktopFileName("org.isolx.isoLX");
	QApplication::setWindowIcon(isolx::theme::appIcon());

	QCommandLineParser parser;
	parser.setApplicationDescription("Create bootable USB drives from ISO and disk images");
	parser.addHelpOption();
	parser.addVersionOption();
	QCommandLineOption isoOpt({ "i", "iso" }, "Select an image at startup.", "file");
	QCommandLineOption devOpt({ "d", "device" }, "Select a device at startup (e.g. /dev/sdb).", "device");
	QCommandLineOption logOpt({ "l", "log" }, "Open the log window at startup.");
	QCommandLineOption langOpt("lang", "Use this language (e.g. fr-FR) instead of the saved or system one.", "code");
	QCommandLineOption verboseOpt("verbose", "Verbose log, also printed to stderr.");
	parser.addOptions({ isoOpt, devOpt, logOpt, langOpt, verboseOpt });
	parser.addPositionalArgument("image", "Image to select (same as --iso).", "[image]");
	parser.process(app);

	isolx::setVerbose(parser.isSet(verboseOpt));

	// Translations: rufus.loc, in the saved language, else the one matching the system locale
	QString locErr;
	const QString locPath = isolx::findDataFile("loc/rufus.loc");
	g_locLoaded = !locPath.isEmpty() && g_loc.load(locPath, &locErr);
	if (!g_locLoaded)
		isolx::logInfo(QStringLiteral("Translations not available: %1").arg(locPath.isEmpty() ? "rufus.loc not found" : locErr));
	QString code = parser.value(langOpt);
	if (code.isEmpty())
		code = QSettings().value("language").toString();
	if (!g_locLoaded || !g_loc.language(code))
		code = g_locLoaded ? g_loc.match(QLocale::system()) : QStringLiteral("en-US");
	applyLanguage(code);

	QString image = parser.value(isoOpt);
	if (image.isEmpty() && !parser.positionalArguments().isEmpty())
		image = parser.positionalArguments().first();
	if (!image.isEmpty())
		image = QFileInfo(image).absoluteFilePath();

	// The window is rebuilt to change the language, keeping the selected image and device
	isolx::MainWindow* w = nullptr;
	std::function<void(const QString&, const QString&)> create = [&](const QString& img, const QString& dev) {
		auto* nw = new isolx::MainWindow;
		nw->setAttribute(Qt::WA_DeleteOnClose);
		QObject::connect(nw, &isolx::MainWindow::languageChangeRequested, nw, [&, nw](const QString& c) {
			QTimer::singleShot(0, [&, nw, c] {
				const QString keepImage = nw->currentImagePath(), keepDevice = nw->currentDevicePath();
				const QPoint pos = nw->pos();
				const bool logShown = nw->logDialog()->isVisible();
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
	const QString shot = qEnvironmentVariable("ISOLX_SCREENSHOT");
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
