/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Format reference: https://github.com/msuhanov/regf/blob/master/Windows%20registry%20file%20format%20specification.md
 */
#include "RegHive.h"

#include <QDateTime>
#include <QFile>
#include <QStringList>

#include <algorithm>
#include <cstring>

namespace isolx {

namespace {

constexpr int kBase = 4096;            // the header, before the hive bins
constexpr int kBinHeader = 32;
constexpr uint32_t kNone = 0xFFFFFFFF;

template <typename T>
void put(QByteArray& b, int off, T v)
{
	for (size_t i = 0; i < sizeof(T); i++)
		b[off + (int)i] = (char)((uint64_t)v >> (8 * i));
}

uint32_t get32(const QByteArray& b, qint64 off)
{
	uint32_t v = 0;
	if (off < 0 || off + 4 > b.size())
		return 0;
	for (int i = 3; i >= 0; i--)
		v = (v << 8) | (uint8_t)b[off + i];
	return v;
}

uint16_t get16(const QByteArray& b, qint64 off)
{
	return off < 0 || off + 2 > b.size() ? 0 : (uint16_t)((uint8_t)b[off] | ((uint8_t)b[off + 1] << 8));
}

uint32_t headerChecksum(const QByteArray& b)
{
	uint32_t x = 0;
	for (int i = 0; i < 508; i += 4)
		x ^= get32(b, i);
	return x == 0 ? 1 : x == kNone ? kNone - 1 : x;
}

QByteArray utf16(const QString& s, bool terminated)
{
	QByteArray b;
	for (const QChar c : s) {
		b.append((char)(c.unicode() & 0xFF));
		b.append((char)(c.unicode() >> 8));
	}
	if (terminated)
		b.append(2, '\0');
	return b;
}

// Owner Administrators, group SYSTEM, full access for both, inherited by the subkeys
QByteArray securityDescriptor()
{
	const QByteArray admins = QByteArray::fromHex("01020000000000052000000020020000");
	const QByteArray system = QByteArray::fromHex("010100000000000512000000");
	auto ace = [](const QByteArray& sid) {
		QByteArray a(8, '\0');
		a[1] = 0x02;  // CONTAINER_INHERIT_ACE
		put<uint16_t>(a, 2, (uint16_t)(8 + sid.size()));
		put<uint32_t>(a, 4, 0x000F003F);  // KEY_ALL_ACCESS
		return a + sid;
	};
	const QByteArray aces = ace(admins) + ace(system);
	QByteArray acl(8, '\0');
	acl[0] = 2;
	put<uint16_t>(acl, 2, (uint16_t)(8 + aces.size()));
	put<uint16_t>(acl, 4, 2);
	acl += aces;
	QByteArray sd(20, '\0');
	sd[0] = 1;
	put<uint16_t>(sd, 2, 0x8004);  // SE_SELF_RELATIVE | SE_DACL_PRESENT
	put<uint32_t>(sd, 4, 20);
	put<uint32_t>(sd, 8, (uint32_t)(20 + admins.size()));
	put<uint32_t>(sd, 16, (uint32_t)(20 + admins.size() + system.size()));
	return sd + admins + system + acl;
}

class HiveWriter {
public:
	QByteArray write(const RegKey& root, const QString& fileName)
	{
		m_time = ((uint64_t)QDateTime::currentSecsSinceEpoch() + 11644473600ull) * 10000000ull;
		const QByteArray sd = securityDescriptor();
		QByteArray sk(20, '\0');
		memcpy(sk.data(), "sk", 2);
		put<uint32_t>(sk, 12, countKeys(root));
		put<uint32_t>(sk, 16, (uint32_t)sd.size());
		sk += sd;
		m_security = alloc((int)sk.size());
		put<uint32_t>(sk, 4, m_security);  // the only one: a list of itself
		put<uint32_t>(sk, 8, m_security);
		fill(m_security, sk);
		const uint32_t rootCell = writeKey(root, 0, true);
		closeBin();

		QByteArray h(kBase, '\0');
		memcpy(h.data(), "regf", 4);
		put<uint32_t>(h, 4, 1);
		put<uint32_t>(h, 8, 1);
		put<uint64_t>(h, 12, m_time);
		put<uint32_t>(h, 20, 1);
		put<uint32_t>(h, 24, 3);
		put<uint32_t>(h, 32, 1);
		put<uint32_t>(h, 36, rootCell);
		put<uint32_t>(h, 40, (uint32_t)m_data.size());
		put<uint32_t>(h, 44, 1);
		const QByteArray name = utf16(fileName.right(31), false);
		memcpy(h.data() + 48, name.constData(), (size_t)name.size());
		put<uint32_t>(h, 508, headerChecksum(h));
		return h + m_data;
	}

private:
	static uint32_t countKeys(const RegKey& k)
	{
		uint32_t n = 1;
		for (const RegKey& s : k.subkeys)
			n += countKeys(s);
		return n;
	}

	// What is left of a bin is a free cell
	void closeBin()
	{
		if (m_used < m_data.size())
			put<int32_t>(m_data, m_used, (int32_t)(m_data.size() - m_used));
		m_used = (int)m_data.size();
	}

	// A cell for 'size' bytes: its offset from the first bin
	uint32_t alloc(int size)
	{
		const int cell = (size + 4 + 7) & ~7;
		if (m_used + cell > m_data.size()) {
			closeBin();
			const int start = (int)m_data.size();
			const int bin = (kBinHeader + cell + 4095) & ~4095;
			m_data.append(bin, '\0');
			memcpy(m_data.data() + start, "hbin", 4);
			put<uint32_t>(m_data, start + 4, (uint32_t)start);
			put<uint32_t>(m_data, start + 8, (uint32_t)bin);
			put<uint64_t>(m_data, start + 20, m_time);
			m_used = start + kBinHeader;
		}
		const int off = m_used;
		put<int32_t>(m_data, off, -cell);
		m_used += cell;
		return (uint32_t)off;
	}

	void fill(uint32_t cell, const QByteArray& content)
	{
		memcpy(m_data.data() + cell + 4, content.constData(), (size_t)content.size());
	}

	uint32_t add(const QByteArray& content)
	{
		const uint32_t c = alloc((int)content.size());
		fill(c, content);
		return c;
	}

	uint32_t writeValue(const RegValue& v)
	{
		const QByteArray name = v.name.toLatin1();
		QByteArray vk(20, '\0');
		memcpy(vk.data(), "vk", 2);
		put<uint16_t>(vk, 2, (uint16_t)name.size());
		if (v.data.size() <= 4) {
			put<uint32_t>(vk, 4, 0x80000000u | (uint32_t)v.data.size());
			memcpy(vk.data() + 8, v.data.constData(), (size_t)v.data.size());
		} else {
			put<uint32_t>(vk, 4, (uint32_t)v.data.size());
			put<uint32_t>(vk, 8, add(v.data));
		}
		put<uint32_t>(vk, 12, v.type);
		put<uint16_t>(vk, 16, 1);  // the name is Latin-1
		return add(vk + name);
	}

	uint32_t writeKey(const RegKey& k, uint32_t parent, bool isRoot)
	{
		const QByteArray name = k.name.toLatin1();
		QByteArray nk(76, '\0');
		const uint32_t cell = alloc(76 + (int)name.size());

		// Windows searches the subkeys by their upper case name
		std::vector<const RegKey*> subs;
		for (const RegKey& s : k.subkeys)
			subs.push_back(&s);
		std::sort(subs.begin(), subs.end(), [](const RegKey* a, const RegKey* b) { return a->name.toUpper() < b->name.toUpper(); });
		uint32_t listCell = kNone, valuesCell = kNone, maxSub = 0, maxName = 0, maxData = 0;
		if (!subs.empty()) {
			QByteArray lf(4, '\0');
			memcpy(lf.data(), "lf", 2);
			put<uint16_t>(lf, 2, (uint16_t)subs.size());
			for (const RegKey* s : subs) {
				QByteArray e(4, '\0');
				put<uint32_t>(e, 0, writeKey(*s, cell, false));
				lf += e + s->name.toLatin1().left(4).leftJustified(4, '\0');
				maxSub = std::max(maxSub, (uint32_t)s->name.size() * 2);
			}
			listCell = add(lf);
		}
		if (!k.values.isEmpty()) {
			QByteArray list((int)k.values.size() * 4, '\0');
			for (int i = 0; i < k.values.size(); i++) {
				put<uint32_t>(list, i * 4, writeValue(k.values[i]));
				maxName = std::max(maxName, (uint32_t)k.values[i].name.size() * 2);
				maxData = std::max(maxData, (uint32_t)k.values[i].data.size());
			}
			valuesCell = add(list);
		}
		memcpy(nk.data(), "nk", 2);
		put<uint16_t>(nk, 2, isRoot ? 0x2C : 0x20);
		put<uint64_t>(nk, 4, m_time);
		put<uint32_t>(nk, 16, parent);
		put<uint32_t>(nk, 20, (uint32_t)subs.size());
		put<uint32_t>(nk, 28, listCell);
		put<uint32_t>(nk, 32, kNone);
		put<uint32_t>(nk, 36, (uint32_t)k.values.size());
		put<uint32_t>(nk, 40, valuesCell);
		put<uint32_t>(nk, 44, m_security);
		put<uint32_t>(nk, 48, kNone);
		put<uint32_t>(nk, 52, maxSub);
		put<uint32_t>(nk, 60, maxName);
		put<uint32_t>(nk, 64, maxData);
		put<uint16_t>(nk, 72, (uint16_t)name.size());
		fill(cell, nk + name);
		return cell;
	}

	QByteArray m_data;
	int m_used = 0;
	uint64_t m_time = 0;
	uint32_t m_security = 0;
};

// ---------------------------------------------------------------- Reading

// The content of a cell, as an offset in the file, or -1
qint64 cellAt(const QByteArray& f, uint32_t off)
{
	const qint64 p = kBase + (qint64)off;
	return off == kNone || p + 8 > f.size() ? -1 : p + 4;
}

QString nameAt(const QByteArray& f, qint64 off, int len, bool latin1)
{
	if (off < 0 || off + len > f.size())
		return {};
	if (latin1)
		return QString::fromLatin1(f.constData() + off, len);
	QString s;
	for (int i = 0; i + 1 < len; i += 2)
		s += QChar(get16(f, off + i));
	return s;
}

qint64 findSubkey(const QByteArray& f, uint32_t listOff, const QString& name, int depth = 0)
{
	const qint64 l = cellAt(f, listOff);
	if (l < 0 || depth > 2)
		return -1;
	const QByteArray sig = f.mid(l, 2);
	const int count = get16(f, l + 2);
	const int step = sig == "lf" || sig == "lh" ? 8 : 4;
	for (int i = 0; i < count; i++) {
		const uint32_t off = get32(f, l + 4 + (qint64)i * step);
		if (sig == "ri") {
			const qint64 r = findSubkey(f, off, name, depth + 1);
			if (r >= 0)
				return r;
			continue;
		}
		const qint64 k = cellAt(f, off);
		if (k < 0 || f.mid(k, 2) != "nk")
			continue;
		if (nameAt(f, k + 76, get16(f, k + 72), get16(f, k + 2) & 0x20).compare(name, Qt::CaseInsensitive) == 0)
			return k;
	}
	return -1;
}

}  // namespace

RegKey& RegKey::sub(const QString& n)
{
	for (RegKey& s : subkeys)
		if (s.name.compare(n, Qt::CaseInsensitive) == 0)
			return s;
	subkeys.push_back({ n, {}, {} });
	return subkeys.back();
}

void RegKey::setString(const QString& n, const QString& v) { values.append({ n, REG_SZ, utf16(v, true) }); }
void RegKey::setBinary(const QString& n, const QByteArray& v) { values.append({ n, REG_BINARY, v }); }

void RegKey::setStrings(const QString& n, const QStringList& v)
{
	QByteArray b;
	for (const QString& s : v)
		b += utf16(s, true);
	values.append({ n, REG_MULTI_SZ, b + QByteArray(2, '\0') });
}

void RegKey::setDword(const QString& n, uint32_t v)
{
	QByteArray b(4, '\0');
	put<uint32_t>(b, 0, v);
	values.append({ n, REG_DWORD, b });
}

QByteArray buildHive(const RegKey& root, const QString& fileName)
{
	return HiveWriter().write(root, fileName);
}

bool changeHiveDword(const QString& hivePath, const QString& keyPath, const QString& valueName, uint32_t value,
                     QString* error)
{
	QFile file(hivePath);
	if (!file.open(QIODevice::ReadWrite)) {
		*error = QStringLiteral("Could not open '%1': %2").arg(hivePath, file.errorString());
		return false;
	}
	if (file.size() < kBase + kBinHeader || file.size() > 512ll * 1024 * 1024) {
		*error = QStringLiteral("'%1' is not a registry hive").arg(hivePath);
		return false;
	}
	const QByteArray f = file.readAll();
	// A hive with changes waiting in its logs is not modified: replaying them could undo this one
	if (!f.startsWith("regf") || get32(f, 4) != get32(f, 8) || get32(f, 508) != headerChecksum(f)) {
		*error = QStringLiteral("'%1' is not a clean registry hive").arg(hivePath);
		return false;
	}
	qint64 key = cellAt(f, get32(f, 36));
	const QStringList parts = keyPath.split('\\', Qt::SkipEmptyParts);
	for (const QString& p : parts) {
		if (key < 0 || f.mid(key, 2) != "nk")
			break;
		key = findSubkey(f, get32(f, key + 28), p);
	}
	if (key < 0 || f.mid(key, 2) != "nk") {
		*error = QStringLiteral("There is no key '%1'").arg(keyPath);
		return false;
	}
	const uint32_t count = get32(f, key + 36);
	const qint64 list = cellAt(f, get32(f, key + 40));
	for (uint32_t i = 0; list >= 0 && i < count && i < 4096; i++) {
		const qint64 v = cellAt(f, get32(f, list + (qint64)i * 4));
		if (v < 0 || f.mid(v, 2) != "vk" ||
		    nameAt(f, v + 20, get16(f, v + 2), get16(f, v + 16) & 1).compare(valueName, Qt::CaseInsensitive) != 0)
			continue;
		if (get32(f, v + 12) != REG_DWORD || get32(f, v + 4) != 0x80000004u)
			break;
		QByteArray d(4, '\0');
		put<uint32_t>(d, 0, value);
		if (!file.seek(v + 8) || file.write(d) != 4 || !file.flush()) {
			*error = QStringLiteral("Could not write '%1': %2").arg(hivePath, file.errorString());
			return false;
		}
		return true;
	}
	*error = QStringLiteral("There is no DWORD '%1' in '%2'").arg(valueName, keyPath);
	return false;
}

}  // namespace isolx
