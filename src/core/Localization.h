/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2013-2025 Pete Batard (Rufus localization.c, parser.c: the .loc format)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Runtime translations from Rufus's rufus.loc (38 languages). isoLX's UI strings are
 * written in English (tr("...")); a string whose English text is in rufus.loc is shown
 * in the selected language. Format specifiers (%s, %d...) become Qt's %1, %2...
 */
#pragma once

#include <QHash>
#include <QList>
#include <QLocale>
#include <QString>
#include <QStringList>
#include <QTranslator>

namespace isolx {

struct LocLanguage {
	QString code;              // "fr-FR"
	QString name;              // "French (Français)"
	QString version;           // "4.14"
	QString base;              // fallback language, "en-US"
	bool rtl = false;          // a "r" attribute: right to left
	QHash<QString, QString> strings;  // "MSG_001" or "IDD_LOG/IDCANCEL" -> text
};

class LocFile {
public:
	bool load(const QString& path, QString* error);
	bool parse(const QByteArray& data, QString* error);
	// Adds the strings of another file to the languages that are already there
	bool merge(const QString& path, QString* error);
	const QList<LocLanguage>& languages() const { return m_langs; }
	const LocLanguage* language(const QString& code) const;
	// The text for a key in a language, following 'b' (base) languages, else English
	QString text(const QString& code, const QString& key) const;
	// text(), with Qt arguments; English when the translation has not the same arguments
	// as English (a few rufus.loc translations drop or add a %s)
	QString qtText(const QString& code, const QString& key) const;
	// Best language for a locale: exact "fr-FR", else the first "fr-*", else en-US
	QString match(const QLocale& locale) const;
	// The keys whose English text is 's' (after normalization)
	QStringList keysForEnglish(const QString& s) const;

	// "%s of %d" -> "%1 of %2" (printf to Qt arguments), "%%" -> "%"
	static QString toQtArgs(const QString& printfText);
	static int argCount(const QString& qtText);

private:
	void buildIndex();

	QList<LocLanguage> m_langs;
	QHash<QString, QStringList> m_english;       // exact English text -> keys
	QHash<QString, QStringList> m_englishFolded; // case folded
};

// A QTranslator for every tr() call of the application
class LocTranslator : public QTranslator {
public:
	LocTranslator(const LocFile* loc, const QString& code) : m_loc(loc), m_code(code) {}
	QString translate(const char* context, const char* sourceText, const char* disambiguation = nullptr,
	                  int n = -1) const override;
	bool isEmpty() const override { return false; }
	QString code() const { return m_code; }

private:
	const LocFile* m_loc;
	QString m_code;
};

// The language in use for lmsg() (set once at startup, with the LocTranslator)
void setUiLanguage(const LocFile* loc, const QString& code);
QString uiLanguage();
const LocFile* uiLocFile();
// Rufus's lmprintf(MSG_xxx): the message in the UI language, with %1, %2... arguments.
// 'english' is used when rufus.loc is not available.
QString lmsg(int id, const char* english);

}  // namespace isolx
