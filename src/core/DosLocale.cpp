/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2024 Pete Batard (Rufus dos_locale.c)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "core/DosLocale.h"
#include "core/Util.h"

#include "dos_locale.h"

#include <QFile>
#include <QProcess>
#include <QRegularExpression>

namespace isolx {

QString dosKeyboardFromXkb(const QString& layoutIn, const QString& variantIn)
{
	QString layout = layoutIn.trimmed().toLower();
	QString variant = variantIn.trimmed().toLower();
	// "ch(fr)" style
	const int p = layout.indexOf('(');
	if (p > 0) {
		variant = layout.mid(p + 1).chopped(1);
		layout = layout.left(p);
	}
	if (layout == "us" && variant.startsWith("dvorak"))
		return "dv";
	if (layout == "ch")
		return variant.startsWith("fr") ? "sf" : "sg";
	if (layout == "ca")
		return (variant.isEmpty() || variant == "fr") ? "cf" : "us";
	if (layout == "be")
		return "be";
	static const struct { const char* xkb; const char* dos; } kMap[] = {
		{ "us", "us" }, { "gb", "uk" }, { "uk", "uk" }, { "ie", "uk" }, { "fr", "fr" }, { "de", "gr" },
		{ "at", "gr" }, { "it", "it" }, { "es", "sp" }, { "pt", "po" }, { "br", "br" }, { "nl", "nl" },
		{ "dk", "dk" }, { "no", "no" }, { "se", "sv" }, { "fi", "su" }, { "pl", "pl" }, { "cz", "cz" },
		{ "sk", "sk" }, { "hu", "hu" }, { "ro", "ro" }, { "ru", "ru" }, { "ua", "ur" }, { "by", "bl" },
		{ "bg", "bg" }, { "gr", "gk" }, { "tr", "tr" }, { "is", "is" }, { "hr", "yu" }, { "si", "yu" },
		{ "ba", "yu" }, { "rs", "yc" }, { "lt", "lt" }, { "lv", "lv" }, { "ee", "et" }, { "il", "il" },
		{ "ara", "ar" }, { "jp", "jp" }, { "latam", "la" }, { "am", "hy" }, { "ge", "ka" }, { "kz", "kk" },
		{ "mk", "mk" }, { "mt", "mt" }, { "al", "sq" }, { "az", "az" }, { "vn", "vi" }, { "mn", "mn" },
		{ "tj", "tj" }, { "tm", "tm" }, { "uz", "uz" }, { "kg", "ky" }, { "fo", "fo" }, { "ph", "ph" },
	};
	for (const auto& m : kMap)
		if (layout == QLatin1String(m.xkb))
			return QString::fromLatin1(m.dos);
	return QString();
}

int dosCodepageFromLanguage(const QString& langIn)
{
	// Windows OEM codepages by language (what GetOEMCP() returns in Rufus)
	const QString lang = langIn.section('.', 0, 0).section('_', 0, 0).section('@', 0, 0).toLower();
	static const struct { const char* lang; int cp; } kMap[] = {
		{ "en", 437 }, { "fr", 850 }, { "de", 850 }, { "it", 850 }, { "es", 850 }, { "pt", 850 },
		{ "nl", 850 }, { "da", 850 }, { "nb", 850 }, { "nn", 850 }, { "no", 850 }, { "sv", 850 },
		{ "fi", 850 }, { "is", 850 }, { "ca", 850 }, { "eu", 850 }, { "gl", 850 }, { "ga", 850 },
		{ "pl", 852 }, { "cs", 852 }, { "sk", 852 }, { "hu", 852 }, { "ro", 852 }, { "hr", 852 },
		{ "sl", 852 }, { "bs", 852 }, { "sq", 852 }, { "sr", 855 }, { "mk", 866 }, { "ru", 866 },
		{ "uk", 866 }, { "be", 866 }, { "bg", 866 }, { "el", 737 }, { "tr", 857 }, { "az", 857 },
		{ "lt", 775 }, { "lv", 775 }, { "et", 775 }, { "he", 862 }, { "ar", 720 }, { "fa", 720 },
		{ "vi", 1258 }, { "th", 874 }, { "ja", 932 }, { "zh", 936 }, { "ko", 949 },
	};
	for (const auto& m : kMap)
		if (lang == QLatin1String(m.lang))
			return m.cp;
	return 437;
}

namespace {

QString xkbFromSession(QString* variant)
{
	// X11/XWayland session
	const QString setxkbmap = findTool("setxkbmap");
	if (!setxkbmap.isEmpty()) {
		QProcess p;
		p.start(setxkbmap, { "-query" });
		if (p.waitForFinished(2000) && p.exitCode() == 0) {
			QString layout;
			for (const QString& l : QString::fromUtf8(p.readAllStandardOutput()).split('\n')) {
				if (l.startsWith("layout:"))
					layout = l.mid(7).trimmed().section(',', 0, 0);
				else if (l.startsWith("variant:"))
					*variant = l.mid(8).trimmed().section(',', 0, 0);
			}
			if (!layout.isEmpty())
				return layout;
		}
	}
	// System default (Debian/Ubuntu)
	const QString kb = readTextFile("/etc/default/keyboard");
	QRegularExpression re("^XKBLAYOUT=\"?([^\",\\n]*)", QRegularExpression::MultilineOption);
	auto m = re.match(kb);
	if (m.hasMatch()) {
		QRegularExpression rv("^XKBVARIANT=\"?([^\",\\n]*)", QRegularExpression::MultilineOption);
		auto mv = rv.match(kb);
		if (mv.hasMatch())
			*variant = mv.captured(1);
		return m.captured(1);
	}
	// systemd (Fedora, Arch...)
	const QString vc = readTextFile("/etc/X11/xorg.conf.d/00-keyboard.conf");
	QRegularExpression rx("Option\\s+\"XkbLayout\"\\s+\"([^\",]*)");
	m = rx.match(vc);
	if (m.hasMatch())
		return m.captured(1);
	return QString();
}

}  // namespace

DosLocale detectDosLocale()
{
	DosLocale l;
	QString variant;
	const QString layout = xkbFromSession(&variant);
	const QString kb = dosKeyboardFromXkb(layout, variant);
	if (!kb.isEmpty())
		l.keyboard = kb;
	QString lang = qEnvironmentVariable("LC_ALL");
	if (lang.isEmpty())
		lang = qEnvironmentVariable("LC_CTYPE");
	if (lang.isEmpty())
		lang = qEnvironmentVariable("LANG");
	l.codepage = dosCodepageFromLanguage(lang);
	return l;
}

bool makeDosLocaleFiles(const DosLocale& in, QByteArray* configSys, QByteArray* autoexecBat, QString* logText)
{
	QStringList log;
	QByteArray kb = in.keyboard.toLatin1();
	unsigned long cp = (unsigned long)in.codepage;

	// We have a keyboard ID, but that doesn't mean it's supported
	int kbdrv = isolx_dos_kbdrv(kb.constData());
	if (kbdrv < 0) {
		log << QStringLiteral("Keyboard id '%1' is not supported - falling back to 'us'").arg(QString::fromLatin1(kb));
		kb = "us";
		kbdrv = isolx_dos_kbdrv(kb.constData());
	}
	auto kbName = [](const char* k) { const char* n = isolx_dos_kb_name(k); return QString::fromLatin1(n ? n : k); };
	auto cpName = [](unsigned long c) { const char* n = isolx_dos_cp_name(c); return QString::fromLatin1(n ? n : "Unknown"); };
	log << QStringLiteral("Will use DOS keyboard '%1' [%2]").arg(QString::fromLatin1(kb), kbName(kb.constData()));

	const char* ega = isolx_dos_ega(cp);
	if (ega == nullptr) {
		// Use the fallback CP from the keyboard, as 437 is not always available
		log << QStringLiteral("Unable to find an EGA file with codepage %1 [%2]").arg(cp).arg(cpName(cp));
		cp = isolx_dos_kbdrv_default_cp(kbdrv);
		ega = "ega.cpx";
	} else {
		cp = isolx_dos_upgrade_cp(cp);
	}
	log << QStringLiteral("Will use codepage %1 [%2]").arg(cp).arg(cpName(cp));

	configSys->clear();
	autoexecBat->clear();
	if (cp == 437 && kb == "us") {
		// Nothing much to do if US/US - just notify in autoexec.bat
		*autoexecBat = QStringLiteral("@echo off\r\nset PATH=.;\\;\\LOCALE\r\necho Using %1 keyboard with %2 codepage [437]\r\n")
			.arg(kbName("us"), cpName(437)).toLatin1();
	} else {
		QByteArray c;
		c += "!MENUCOLOR=7,0\r\nMENU\r\nMENU   FreeDOS Language Selection Menu\r\n";
		c += "MENU   " + QByteArray(31, '\xCD') + "\r\nMENU\r\n";
		c += "MENUDEFAULT=1,5\r\n";
		c += QStringLiteral("MENU 1) Use %1 keyboard with %2 codepage [%3]\r\n").arg(kbName(kb.constData()), cpName(cp)).arg(cp).toLatin1();
		c += QStringLiteral("MENU 2) Use %1 keyboard with %2 codepage [437]\r\n").arg(kbName("us"), cpName(437)).toLatin1();
		c += "MENU\r\n12?\r\n";
		*configSys = c;
		QByteArray a;
		a += "@echo off\r\nset PATH=.;\\;\\LOCALE\r\ndisplay con=(ega,,1)\r\nGOTO %CONFIG%\r\n:1\r\n";
		a += QStringLiteral("mode con codepage prepare=((%1) \\locale\\%2) > NUL\r\n").arg(cp).arg(QString::fromLatin1(ega)).toLatin1();
		a += QStringLiteral("mode con codepage select=%1 > NUL\r\n").arg(cp).toLatin1();
		a += QStringLiteral("keyb %1,,\\locale\\%2\r\n").arg(QString::fromLatin1(kb), QString::fromLatin1(isolx_dos_kbdrv_name(kbdrv))).toLatin1();
		a += ":2\r\n";
		*autoexecBat = a;
	}
	if (logText)
		*logText = log.join('\n');
	return true;
}

}  // namespace isolx
