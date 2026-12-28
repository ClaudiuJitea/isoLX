/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2022-2026 Pete Batard (Rufus wue.c)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "WimInfo.h"

#include <QStringDecoder>
#include <QXmlStreamReader>

#include <cstring>

namespace isolx {

namespace {

constexpr size_t kHeaderSize = 208;
constexpr int kXmlReshdr = 72;              // rhXmlData in WIMHEADER_V1_PACKED
constexpr uint8_t kResFlagCompressed = 0x04;
constexpr uint64_t kMaxXml = 64 * 1024 * 1024;

uint64_t le64(const char* p)
{
	uint64_t v = 0;
	for (int i = 7; i >= 0; i--)
		v = (v << 8) | (uint8_t)p[i];
	return v;
}

}  // namespace

QString WimImage::label() const
{
	if (!displayName.isEmpty())
		return displayName;
	if (!description.isEmpty())
		return description;
	return QStringLiteral("Unknown Windows Version");
}

bool readWimXml(const WimRead& read, QByteArray* xml, QString* error)
{
	QByteArray hdr;
	if (!read(0, kHeaderSize, &hdr) || hdr.size() != (int)kHeaderSize) {
		*error = "Could not read the WIM header";
		return false;
	}
	if (memcmp(hdr.constData(), "MSWIM\0\0\0", 8) != 0) {
		*error = memcmp(hdr.constData(), "WLPWM\0\0\0", 8) == 0 ? QStringLiteral("Pipable WIMs are not supported")
		                                                       : QStringLiteral("Not a WIM file");
		return false;
	}
	const char* r = hdr.constData() + kXmlReshdr;
	const uint64_t sizeInWim = le64(r) & 0x00FFFFFFFFFFFFFFull;
	const uint8_t flags = (uint8_t)r[7];
	const uint64_t offset = le64(r + 8);
	const uint64_t size = le64(r + 16);
	if (size == 0 || size > kMaxXml || (flags & kResFlagCompressed) || sizeInWim != size) {
		*error = "The WIM XML index is missing or compressed";
		return false;
	}
	if (!read(offset, (size_t)size, xml) || xml->size() != (int)size) {
		*error = "Could not read the WIM XML index";
		return false;
	}
	return true;
}

bool parseWimXml(const QByteArray& raw, QList<WimImage>* images)
{
	images->clear();
	QString text;
	if (raw.startsWith("\xFF\xFE") || (raw.size() > 1 && raw[1] == '\0'))
		text = QStringDecoder(QStringDecoder::Utf16LE)(raw);
	else
		text = QString::fromUtf8(raw);
	if (text.startsWith(QChar(0xFEFF)))
		text.remove(0, 1);
	QXmlStreamReader x(text);
	QStringList path;
	WimImage* cur = nullptr;
	while (!x.atEnd()) {
		x.readNext();
		if (x.isStartElement()) {
			path << x.name().toString().toUpper();
			if (path.size() == 2 && path[0] == "WIM" && path[1] == "IMAGE") {
				images->append(WimImage());
				cur = &images->last();
				cur->index = x.attributes().value("INDEX").toInt();
			}
		} else if (x.isEndElement()) {
			if (path.size() == 2)
				cur = nullptr;
			path.removeLast();
		} else if (x.isCharacters() && !x.isWhitespace() && cur && path.size() >= 3) {
			const QString t = x.text().toString().trimmed();
			const QString rel = path.mid(2).join('/');
			if (rel == "NAME") cur->name = t;
			else if (rel == "DISPLAYNAME") cur->displayName = t;
			else if (rel == "DESCRIPTION") cur->description = t;
			else if (rel == "TOTALBYTES") cur->totalBytes = t.toULongLong();
			else if (rel == "WINDOWS/EDITIONID") cur->editionId = t;
			else if (rel == "WINDOWS/ARCH") cur->arch = t;
			else if (rel == "WINDOWS/VERSION/MAJOR") cur->major = (uint16_t)t.toUInt();
			else if (rel == "WINDOWS/VERSION/MINOR") cur->minor = (uint16_t)t.toUInt();
			else if (rel == "WINDOWS/VERSION/BUILD") cur->build = (uint16_t)t.toUInt();
			else if (rel == "WINDOWS/VERSION/SPBUILD") cur->spBuild = (uint16_t)t.toUInt();
			else if (rel == "WINDOWS/LANGUAGES/LANGUAGE") cur->languages << t;
		}
	}
	// Index order, with images that have no INDEX numbered in order
	for (int i = 0; i < images->size(); i++)
		if ((*images)[i].index <= 0)
			(*images)[i].index = i + 1;
	return !x.hasError() && !images->isEmpty();
}

WinVersion windowsVersion(const WimImage& im)
{
	WinVersion v{ im.major, im.minor, im.build, im.spBuild };
	if (v.major <= 5) {
		// No XP or earlier
		v.major = 0;
		v.minor = 0;
	} else if (v.major == 6) {
		switch (v.minor) {
		case 0: v.major = 0; break;                  // No Vista
		case 1: v.major = 7; v.minor = 0; break;
		case 2: v.major = 8; v.minor = 0; break;
		case 3: v.major = 8; v.minor = 1; break;
		case 4: v.major = 10; v.minor = 0; break;
		default: break;
		}
	} else if (v.major == 10 && v.build > 20000) {
		v.major = 11;
	}
	return v;
}

}  // namespace isolx
