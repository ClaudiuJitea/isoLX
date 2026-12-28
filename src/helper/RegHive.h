/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Windows registry hives (regf 1.3), as far as Windows To Go needs them: writing a small new
 * hive (the boot configuration store), and changing a DWORD that an existing hive holds.
 */
#pragma once

#include <QByteArray>
#include <QList>
#include <QString>
#include <cstdint>
#include <vector>

namespace isolx {

constexpr uint32_t REG_SZ = 1;
constexpr uint32_t REG_BINARY = 3;
constexpr uint32_t REG_DWORD = 4;
constexpr uint32_t REG_MULTI_SZ = 7;

struct RegValue {
	QString name;
	uint32_t type = REG_SZ;
	QByteArray data;
};

struct RegKey {
	QString name;  // ASCII
	QList<RegValue> values;
	std::vector<RegKey> subkeys;

	RegKey& sub(const QString& n);  // added when missing
	void setString(const QString& n, const QString& v);
	void setStrings(const QString& n, const QStringList& v);
	void setBinary(const QString& n, const QByteArray& v);
	void setDword(const QString& n, uint32_t v);
};

// The bytes of a hive file. 'fileName' is only informative (it is stored in the header).
QByteArray buildHive(const RegKey& root, const QString& fileName);

// Changes a REG_DWORD that exists in a hive file. False, with the file untouched, when the
// key or the value is not there.
bool changeHiveDword(const QString& hivePath, const QString& keyPath, const QString& valueName, uint32_t value,
                     QString* error);

}  // namespace isolx
