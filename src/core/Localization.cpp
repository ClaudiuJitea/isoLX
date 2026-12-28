/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2013-2025 Pete Batard (Rufus localization.c, parser.c)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "Localization.h"

#include <QFile>
#include <QRegularExpression>

namespace isolx {

namespace {

// Reads a quoted string at 'p' (on '"'), with C escapes. Returns false if unterminated.
bool readQuoted(const QString& line, int* p, QString* out)
{
	int i = *p;
	if (i >= line.size() || line[i] != '"')
		return false;
	i++;
	while (i < line.size()) {
		const QChar c = line[i];
		if (c == '"') {
			*p = i + 1;
			return true;
		}
		if (c == '\\' && i + 1 < line.size()) {
			const QChar e = line[i + 1];
			switch (e.unicode()) {
			case 'n': out->append('\n'); break;
			case 't': out->append('\t'); break;
			case 'r': out->append('\r'); break;
			default: out->append(e); break;   // \" \\ and anything else
			}
			i += 2;
			continue;
		}
		out->append(c);
		i++;
	}
	return false;
}

QString productName(QString s)
{
	static const QRegularExpression rufus(QStringLiteral("\\bRufus\\b"));
	return s.replace(rufus, QStringLiteral("isoLX"));
}

}  // namespace

QString LocFile::toQtArgs(const QString& s)
{
	// printf conversions as Rufus uses them: flags, width, precision, length, conversion
	static const QRegularExpression spec(QStringLiteral("%(%|[-+ #0]*[0-9]*(?:\\.[0-9]+)?(?:hh|h|ll|l|I64|z|j|t)?[diouxXcsSfeEgGp])"));
	QString out;
	int last = 0, n = 0;
	auto it = spec.globalMatch(s);
	while (it.hasNext()) {
		const auto m = it.next();
		out += s.mid(last, m.capturedStart() - last);
		out += m.captured(1) == "%" ? QStringLiteral("%") : QStringLiteral("%%1").arg(++n);
		last = (int)m.capturedEnd();
	}
	out += s.mid(last);
	return out;
}

bool LocFile::load(const QString& path, QString* error)
{
	QFile f(path);
	if (!f.open(QIODevice::ReadOnly)) {
		*error = QStringLiteral("Could not open %1: %2").arg(path, f.errorString());
		return false;
	}
	return parse(f.readAll(), error);
}

bool LocFile::parse(const QByteArray& data, QString* error)
{
	m_langs.clear();
	const QStringList lines = QString::fromUtf8(data).split('\n');
	LocLanguage* cur = nullptr;
	QString group, key;
	QString* text = nullptr;   // the string being continued
	for (int ln = 0; ln < lines.size(); ln++) {
		QString line = lines[ln];
		line.remove('\r');
		const QString t = line.trimmed();
		if (t.isEmpty() || t.startsWith('#')) {
			text = nullptr;
			continue;
		}
		// Continuation of the previous "t" string: a line that starts with blanks and a quote
		if (t.startsWith('"') && text && (line.startsWith(' ') || line.startsWith('\t'))) {
			int p = (int)line.indexOf('"');
			if (!readQuoted(line, &p, text)) {
				*error = QStringLiteral("line %1: unterminated string").arg(ln + 1);
				return false;
			}
			continue;
		}
		text = nullptr;
		const QChar cmd = t[0];
		if (t.size() > 1 && t[1] != ' ' && t[1] != '\t')
			continue;
		int p = 1;
		while (p < t.size() && (t[p] == ' ' || t[p] == '\t'))
			p++;
		switch (cmd.unicode()) {
		case 'l': {
			m_langs.append(LocLanguage());
			cur = &m_langs.last();
			group.clear();
			QString code, name;
			if (!readQuoted(t, &p, &code)) {
				*error = QStringLiteral("line %1: bad language line").arg(ln + 1);
				return false;
			}
			while (p < t.size() && t[p] == ' ')
				p++;
			readQuoted(t, &p, &name);
			cur->code = code;
			cur->name = name;
			break;
		}
		case 'v':
			if (cur)
				cur->version = t.mid(p).trimmed();
			break;
		case 'b':
			if (cur) {
				QString b;
				readQuoted(t, &p, &b);
				cur->base = b;
			}
			break;
		case 'a':
			if (cur) {
				QString a;
				readQuoted(t, &p, &a);
				cur->rtl = a.contains('r');
			}
			break;
		case 'g':
			group = t.mid(p).trimmed();
			break;
		case 't': {
			if (!cur)
				break;
			int e = p;
			while (e < t.size() && t[e] != ' ' && t[e] != '\t')
				e++;
			const QString id = t.mid(p, e - p);
			while (e < t.size() && (t[e] == ' ' || t[e] == '\t'))
				e++;
			key = id.startsWith("MSG_") || group.isEmpty() ? id : group + "/" + id;
			QString& s = cur->strings[key];
			s.clear();
			if (!readQuoted(t, &e, &s)) {
				*error = QStringLiteral("line %1: unterminated string").arg(ln + 1);
				return false;
			}
			text = &s;
			break;
		}
		default:
			break;   // other commands (font, size, move...) are about Windows dialog layout
		}
	}
	if (!language("en-US")) {
		*error = "The translation file has no en-US section";
		return false;
	}
	buildIndex();
	return true;
}

bool LocFile::merge(const QString& path, QString* error)
{
	LocFile other;
	if (!other.load(path, error))
		return false;
	for (LocLanguage& l : m_langs)
		if (const LocLanguage* add = other.language(l.code))
			for (auto it = add->strings.cbegin(); it != add->strings.cend(); ++it)
				if (!l.strings.contains(it.key()))
					l.strings.insert(it.key(), it.value());
	buildIndex();
	return true;
}

void LocFile::buildIndex()
{
	m_english.clear();
	m_englishFolded.clear();
	const LocLanguage* en = language("en-US");
	if (!en)
		return;
	for (auto it = en->strings.cbegin(); it != en->strings.cend(); ++it) {
		const QString norm = toQtArgs(it.value());
		m_english[norm].append(it.key());
		m_englishFolded[norm.toCaseFolded()].append(it.key());
	}
	// Deterministic choice when an English text has several keys: MSG_ entries first
	for (auto* h : { &m_english, &m_englishFolded })
		for (auto it = h->begin(); it != h->end(); ++it)
			std::sort(it->begin(), it->end(), [](const QString& a, const QString& b) {
				const bool am = a.startsWith("MSG_"), bm = b.startsWith("MSG_");
				return am != bm ? am : a < b;
			});
}

const LocLanguage* LocFile::language(const QString& code) const
{
	for (const LocLanguage& l : m_langs)
		if (l.code.compare(code, Qt::CaseInsensitive) == 0)
			return &l;
	return nullptr;
}

QString LocFile::text(const QString& code, const QString& key) const
{
	QString c = code;
	for (int depth = 0; depth < 4 && !c.isEmpty(); depth++) {
		const LocLanguage* l = language(c);
		if (!l)
			break;
		auto it = l->strings.constFind(key);
		if (it != l->strings.cend())
			return *it;
		c = l->base;
	}
	const LocLanguage* en = language("en-US");
	return en ? en->strings.value(key) : QString();
}

int LocFile::argCount(const QString& s)
{
	static const QRegularExpression arg(QStringLiteral("%[1-9]"));
	return (int)s.count(arg);
}

QString LocFile::qtText(const QString& code, const QString& key) const
{
	const QString t = toQtArgs(text(code, key));
	const LocLanguage* en = language("en-US");
	if (!en || !en->strings.contains(key))
		return t;
	const QString e = toQtArgs(en->strings.value(key));
	return argCount(t) == argCount(e) ? t : e;
}

QString LocFile::match(const QLocale& locale) const
{
	const QString name = locale.name().replace('_', '-');   // "fr-FR"
	if (language(name))
		return language(name)->code;
	const QString prefix = name.section('-', 0, 0) + "-";
	for (const LocLanguage& l : m_langs)
		if (l.code.startsWith(prefix, Qt::CaseInsensitive))
			return l.code;
	return QStringLiteral("en-US");
}

QStringList LocFile::keysForEnglish(const QString& s) const
{
	auto it = m_english.constFind(s);
	if (it != m_english.cend())
		return *it;
	return m_englishFolded.value(s.toCaseFolded());
}

namespace {
const LocFile* g_loc = nullptr;
QString g_code = QStringLiteral("en-US");
}  // namespace

void setUiLanguage(const LocFile* loc, const QString& code)
{
	g_loc = loc;
	g_code = code;
}

QString uiLanguage()
{
	return g_code;
}

const LocFile* uiLocFile()
{
	return g_loc;
}

QString lmsg(int id, const char* english)
{
	if (g_loc) {
		const QString t = g_loc->qtText(g_code, QStringLiteral("MSG_%1").arg(id, 3, 10, QChar('0')));
		if (!t.isEmpty())
			return productName(t);
	}
	return productName(LocFile::toQtArgs(QString::fromUtf8(english)));
}

QString LocTranslator::translate(const char*, const char* sourceText, const char*, int) const
{
	if (!m_loc || !sourceText || m_code.compare("en-US", Qt::CaseInsensitive) == 0)
		return {};
	const QString src = QString::fromUtf8(sourceText);
	const QStringList keys = m_loc->keysForEnglish(src);
	if (keys.isEmpty())
		return {};
	QString out = m_loc->qtText(m_code, keys.first());
	if (LocFile::argCount(out) != LocFile::argCount(src))
		return {};
	out = productName(out);
	// isoLX shows some labels in capitals ("START", "SELECT"), as Rufus does
	bool upper = false;
	for (const QChar c : src) {
		if (c.isLower())
			return out;
		upper = upper || c.isUpper();
	}
	return upper ? out.toUpper() : out;
}

}  // namespace isolx
