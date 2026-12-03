/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2026 Pete Batard (Rufus rufus.c: BootCheck, pki.c, stdio.c)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "core/BootFiles.h"
#include "core/ImageScanner.h"
#include "core/Log.h"
#include "core/Util.h"

#include "db.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QStandardPaths>

#include <array>
#include <cstring>

namespace isolx {

namespace {

// Rufus's public key (pki.c: rsa_pubkey_modulus, big endian, without openssl's 0x00 sign byte)
const uint8_t kRsaModulus[256] = {
	0xb6, 0x40, 0x7d, 0xd1, 0x98, 0x7b, 0x81, 0x9e, 0xbe, 0x23, 0x0f, 0x32, 0x5d, 0x55,
	0x60, 0xc6, 0xbf, 0xb4, 0x41, 0xbb, 0x43, 0x1b, 0xf1, 0xe1, 0xe6, 0xf9, 0x2b, 0xd6, 0xdd,
	0x11, 0x50, 0xe8, 0xb9, 0x3f, 0x19, 0x97, 0x5e, 0xa7, 0x8b, 0x4a, 0x30, 0xc6, 0x76, 0x58,
	0x72, 0x1c, 0xac, 0xff, 0xa1, 0xf8, 0x96, 0x6c, 0x51, 0x5d, 0x13, 0x11, 0xe3, 0x5b, 0x11,
	0x82, 0xf5, 0x9a, 0x69, 0xe4, 0x28, 0x97, 0x0f, 0xca, 0x1f, 0x02, 0xea, 0x1f, 0x7d, 0xdc,
	0xf9, 0xfc, 0x79, 0x2f, 0x61, 0xff, 0x8e, 0x45, 0x60, 0x65, 0xba, 0x37, 0x9b, 0xde, 0x49,
	0x05, 0x6a, 0xa8, 0xfd, 0x70, 0xd0, 0x0c, 0x79, 0xb6, 0xd7, 0x81, 0xaa, 0x54, 0xc3, 0xc6,
	0x4a, 0x87, 0xa0, 0x45, 0xee, 0xca, 0xd5, 0xd5, 0xc5, 0xc2, 0xac, 0x86, 0x42, 0xb3, 0x58,
	0x27, 0xd2, 0x43, 0xb9, 0x37, 0xf2, 0xe6, 0x75, 0x66, 0x17, 0x53, 0xd0, 0x38, 0xd0, 0xc6,
	0x57, 0xc2, 0x55, 0x36, 0xa2, 0x43, 0x87, 0xea, 0x24, 0xf0, 0x96, 0xec, 0x34, 0xdd, 0x79,
	0x4d, 0x80, 0x54, 0x9d, 0x84, 0x81, 0xa7, 0xcf, 0x0c, 0xa5, 0x7c, 0xd6, 0x63, 0xfa, 0x7a,
	0x66, 0x30, 0xa9, 0x50, 0xee, 0xf0, 0xe5, 0xf8, 0xa2, 0x2d, 0xac, 0xfc, 0x24, 0x21, 0xfe,
	0xef, 0xe8, 0xd3, 0x6f, 0x0e, 0x27, 0xb0, 0x64, 0x22, 0x95, 0x3e, 0x6d, 0xa6, 0x66, 0x97,
	0xc6, 0x98, 0xc2, 0x47, 0xb3, 0x98, 0x69, 0x4d, 0xb1, 0xb5, 0xd3, 0x6f, 0x43, 0xf5, 0xd7,
	0xa5, 0x13, 0x5e, 0x8c, 0x28, 0x4f, 0x62, 0x4e, 0x01, 0x48, 0x0a, 0x63, 0x89, 0xe7, 0xca,
	0x34, 0xaa, 0x7d, 0x2f, 0xbb, 0x70, 0xe0, 0x31, 0xbb, 0x39, 0x49, 0xa3, 0xd2, 0xc9, 0x2e,
	0xa6, 0x30, 0x54, 0x9a, 0x5c, 0x4d, 0x58, 0x17, 0xd9, 0xfc, 0x3a, 0x43, 0xe6, 0x8e, 0x2a,
	0x18, 0xe9
};

// 2048-bit numbers as 64 little-endian 32-bit limbs, Montgomery arithmetic.
// Only used to check public signatures, so constant time does not matter.
constexpr int kLimbs = 64;
using Big = std::array<uint32_t, kLimbs>;

Big fromBytes(const uint8_t* be)
{
	Big r{};
	for (int i = 0; i < kLimbs; i++) {
		const uint8_t* p = be + 256 - 4 * (i + 1);
		r[i] = (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
	}
	return r;
}

void toBytes(const Big& a, uint8_t* be)
{
	for (int i = 0; i < kLimbs; i++) {
		uint8_t* p = be + 256 - 4 * (i + 1);
		p[0] = (uint8_t)(a[i] >> 24);
		p[1] = (uint8_t)(a[i] >> 16);
		p[2] = (uint8_t)(a[i] >> 8);
		p[3] = (uint8_t)a[i];
	}
}

// a >= b
bool geq(const Big& a, const Big& b)
{
	for (int i = kLimbs - 1; i >= 0; i--)
		if (a[i] != b[i])
			return a[i] > b[i];
	return true;
}

void subInPlace(Big& a, const Big& b)
{
	uint64_t borrow = 0;
	for (int i = 0; i < kLimbs; i++) {
		const uint64_t d = (uint64_t)a[i] - b[i] - borrow;
		a[i] = (uint32_t)d;
		borrow = (d >> 63) & 1;
	}
}

// Montgomery product a * b * R^-1 mod n (CIOS), R = 2^2048
Big montMul(const Big& a, const Big& b, const Big& n, uint32_t n0inv)
{
	uint32_t t[kLimbs + 2] = {};
	for (int i = 0; i < kLimbs; i++) {
		uint64_t c = 0;
		for (int j = 0; j < kLimbs; j++) {
			const uint64_t s = (uint64_t)t[j] + (uint64_t)a[j] * b[i] + c;
			t[j] = (uint32_t)s;
			c = s >> 32;
		}
		uint64_t s = (uint64_t)t[kLimbs] + c;
		t[kLimbs] = (uint32_t)s;
		t[kLimbs + 1] = (uint32_t)(s >> 32);
		const uint32_t m = t[0] * n0inv;
		c = ((uint64_t)t[0] + (uint64_t)m * n[0]) >> 32;
		for (int j = 1; j < kLimbs; j++) {
			s = (uint64_t)t[j] + (uint64_t)m * n[j] + c;
			t[j - 1] = (uint32_t)s;
			c = s >> 32;
		}
		s = (uint64_t)t[kLimbs] + c;
		t[kLimbs - 1] = (uint32_t)s;
		t[kLimbs] = t[kLimbs + 1] + (uint32_t)(s >> 32);
	}
	Big r;
	std::memcpy(r.data(), t, sizeof(r));
	if (t[kLimbs] || geq(r, n))
		subInPlace(r, n);
	return r;
}

// s^65537 mod n
Big rsaPublic(const Big& s, const Big& n)
{
	// n0inv = -n^-1 mod 2^32 (Newton iteration, n is odd)
	uint32_t inv = 1;
	for (int i = 0; i < 5; i++)
		inv *= 2 - n[0] * inv;
	const uint32_t n0inv = (uint32_t)(0 - inv);
	// R^2 mod n by doubling 1, 2 * 2048 times
	Big r2{};
	r2[0] = 1;
	for (int i = 0; i < 2 * 32 * kLimbs; i++) {
		uint32_t carry = 0;
		for (int j = 0; j < kLimbs; j++) {
			const uint32_t v = r2[j];
			r2[j] = (v << 1) | carry;
			carry = v >> 31;
		}
		if (carry || geq(r2, n))
			subInPlace(r2, n);
	}
	const Big sm = montMul(s, r2, n, n0inv);  // s in Montgomery form
	Big x = sm;
	for (int i = 0; i < 16; i++)
		x = montMul(x, x, n, n0inv);  // s^(2^16)
	x = montMul(x, sm, n, n0inv);     // s^65537
	Big one{};
	one[0] = 1;
	return montMul(x, one, n, n0inv);
}

QString cacheFile(const QString& rel)
{
	return bootFilesCacheDir() + "/" + rel;
}

}  // namespace

SyslinuxVersion embeddedSyslinux(int index)
{
	static SyslinuxVersion cache[2];
	static bool done[2] = { false, false };
	index = index ? 1 : 0;
	if (!done[index]) {
		done[index] = true;
		QFile f(findDataFile(index ? "syslinux/ldlinux_v6.sys" : "syslinux/ldlinux_v4.sys"));
		if (f.open(QIODevice::ReadOnly)) {
			QByteArray buf = f.readAll();
			buf.append('\0');
			cache[index].version = syslinuxVersion(buf, &cache[index].str, &cache[index].ext);
		}
		if (cache[index].version == 0) {
			// Data files missing: report the versions isoLX ships
			cache[index].version = index ? 0x0604 : 0x0407;
			cache[index].str = index ? "6.04" : "4.07";
			cache[index].ext = index ? "/pre1" : "";
		}
	}
	return cache[index];
}

QString bootFilesCacheDir()
{
	return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/isolx/files";
}

QByteArray sha256(const QByteArray& data)
{
	return QCryptographicHash::hash(data, QCryptographicHash::Sha256);
}

bool isKnownBootFile(const QByteArray& data)
{
	const QByteArray h = sha256(data);
	for (size_t i = 0; i + 32 <= sizeof(sha256db); i += 32)
		if (std::memcmp(&sha256db[i], h.constData(), 32) == 0)
			return true;
	return false;
}

bool verifyRufusSignature(const QByteArray& data, const QByteArray& signature)
{
	if (signature.size() != kRsaSignatureSize)
		return false;
	const Big n = fromBytes(kRsaModulus);
	const Big s = fromBytes(reinterpret_cast<const uint8_t*>(signature.constData()));
	if (geq(s, n))
		return false;
	uint8_t em[256];
	toBytes(rsaPublic(s, n), em);
	// EMSA-PKCS1-v1_5: 00 01 FF..FF 00 DigestInfo(SHA-256) hash
	static const uint8_t kDigestInfo[] = { 0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01,
		0x65, 0x03, 0x04, 0x02, 0x01, 0x05, 0x00, 0x04, 0x20 };
	const QByteArray h = sha256(data);
	const size_t tLen = sizeof(kDigestInfo) + 32;
	const size_t psEnd = 256 - tLen - 1;
	if (em[0] != 0x00 || em[1] != 0x01 || em[psEnd] != 0x00)
		return false;
	for (size_t i = 2; i < psEnd; i++)
		if (em[i] != 0xff)
			return false;
	return std::memcmp(&em[psEnd + 1], kDigestInfo, sizeof(kDigestInfo)) == 0 &&
	       std::memcmp(&em[psEnd + 1 + sizeof(kDigestInfo)], h.constData(), 32) == 0;
}

bool readCachedBootFile(const QString& path, QByteArray* data)
{
	QFile f(path);
	if (!f.exists() || !f.open(QIODevice::ReadOnly))
		return false;
	const QByteArray d = f.readAll();
	QFile sf(path + ".sig");
	bool ok = false;
	if (sf.open(QIODevice::ReadOnly))
		ok = verifyRufusSignature(d, sf.readAll());
	if (!ok)
		ok = isKnownBootFile(d);
	if (!ok) {
		logInfo(QStringLiteral("Signature for local '%1' is missing or invalid - ignoring it").arg(path));
		return false;
	}
	if (data)
		*data = d;
	return true;
}

BootFilesPlan planBootFiles(int bootType, const ImageReport* img, int partitionScheme, int targetSystem)
{
	BootFilesPlan plan;
	auto addFile = [&](BootFileNeed::Kind kind, const QString& name, const QString& rel, const QStringList& fallbacks = {}) {
		BootFileNeed f{ kind, name, rel, fallbacks, QString() };
		if (readCachedBootFile(cacheFile(rel)))
			f.cachedPath = cacheFile(rel);
		plan.files.push_back(f);
	};
	auto allCached = [&]() {
		for (const auto& f : plan.files)
			if (f.cachedPath.isEmpty())
				return false;
		return true;
	};

	if (bootType == BT_IMAGE && img) {
		// If the selected target doesn't include BIOS, no GRUB/Syslinux files are needed
		if (targetSystem != TT_BIOS || partitionScheme != PS_MBR)
			return plan;
		if (img->hasSyslinux() && (img->slVersion >> 8) >= 5) {
			// Unlike v4 and earlier, Syslinux v5+ versions are INCOMPATIBLE with one another
			const SyslinuxVersion emb = embeddedSyslinux(1);
			if (img->slVersion != emb.version || img->slVersionExt != emb.ext) {
				const QString dir = QStringLiteral("syslinux-%1%2").arg(img->slVersionStr, img->slVersionExt);
				const QString base = QStringLiteral("syslinux-%1").arg(img->slVersionStr);
				for (const char* ext : { "sys", "bss" }) {
					QStringList fb;
					if (!img->slVersionExt.isEmpty())
						fb << QStringLiteral("%1/ldlinux.%2").arg(base, ext);
					addFile(QString(ext) == "sys" ? BootFileNeed::Kind::SyslinuxSys : BootFileNeed::Kind::SyslinuxBss,
						QStringLiteral("ldlinux.%1").arg(ext), QStringLiteral("%1/ldlinux.%2").arg(dir, ext), fb);
				}
				if (allCached()) {
					logInfo(QStringLiteral("Will reuse 'ldlinux.sys' and 'ldlinux.bss' from '%1/%2/' for Syslinux installation")
						.arg(bootFilesCacheDir(), dir));
					return plan;
				}
				plan.title = QObject::tr("Download required");
				plan.question = QObject::tr(
					"This image uses Syslinux %1%2 but this application only includes the installation files for "
					"Syslinux %3%4.\n\nAs new versions of Syslinux are not compatible with one another, and it "
					"wouldn't be possible for isoLX to include them all, two additional files must be downloaded "
					"from the Internet ('ldlinux.sys' and 'ldlinux.bss'):\n- Select 'Yes' to connect to the "
					"Internet and download these files\n- Select 'No' to cancel the operation\n\nNote: The files "
					"will be downloaded in the application's directory and will be reused automatically if present.")
					.arg(img->slVersionStr, img->slVersionExt, emb.str, emb.ext);
				plan.onDecline = BootFilesPlan::OnDecline::Abort;
				plan.allowCancel = false;
				// If the version matches the embedded one (only the extra differs), use it as a last resort
				plan.failIsFatal = img->slVersion != emb.version;
				plan.failNote = "Could not download the file - will try to use embedded version instead";
				return plan;
			}
		}
		// Syslinux has precedence over GRUB for the boot records, so core.img is only used without it
		if (!img->hasSyslinux() && img->hasGrub2 && !img->grub2Version.isEmpty() && img->grub2Version != kGrub2EmbeddedVersion) {
			// The version (which may have the ISO label appended) is broken at '.' or '-'
			// until a match is found on the server
			QStringList candidates;
			const QString v = img->grub2Version;
			for (int i = v.size(); i > 0; i--) {
				if (i < v.size() && v[i] != '.' && v[i] != '-')
					continue;
				candidates << QStringLiteral("grub-%1/core.img").arg(v.left(i));
			}
			// A cached copy of any of the candidates (the first one is the full version)
			for (const QString& c : candidates) {
				if (readCachedBootFile(cacheFile(c))) {
					plan.files.push_back({ BootFileNeed::Kind::Grub2Core, "core.img", c, {}, cacheFile(c) });
					logInfo(QStringLiteral("Will reuse 'core.img' from '%1/%2' for Grub 2.x installation")
						.arg(bootFilesCacheDir(), c.section('/', 0, 0)));
					return plan;
				}
			}
			plan.files.push_back({ BootFileNeed::Kind::Grub2Core, "core.img", candidates.first(), candidates.mid(1), QString() });
			plan.title = QObject::tr("Download required");
			plan.question = QObject::tr(
				"This image uses Grub %1 but the application only includes the installation files for Grub %2.\n\n"
				"As different versions of Grub may not be compatible with one another, and it is not possible to "
				"include all of them, isoLX will attempt to locate a version of the Grub installation file "
				"('core.img') that matches the one from your image:\n- Select 'Yes' to connect to the Internet "
				"and attempt to download it\n- Select 'No' to use the default version from isoLX\n- Select "
				"'Cancel' to abort the operation\n\nNote: The file will be downloaded in the application's "
				"directory and will be reused automatically if present. If no match can be found online, then "
				"the default version will be used.").arg(img->grub2Version, kGrub2EmbeddedVersion);
			plan.onDecline = BootFilesPlan::OnDecline::UseEmbedded;
			plan.failIsFatal = false;
			plan.failNote = "core.img was not found - will use embedded version";
		}
		return plan;
	}

	if (bootType == BT_SYSLINUX_V6 || bootType == BT_GRUB4DOS) {
		const bool sl = bootType == BT_SYSLINUX_V6;
		const QString file = sl ? "ldlinux.c32" : "grldr";
		const QString rel = sl ? QStringLiteral("syslinux-%1/ldlinux.c32").arg(embeddedSyslinux(1).str)
		                       : QStringLiteral("grub4dos-%1/grldr").arg(kGrub4dosVersion);
		addFile(sl ? BootFileNeed::Kind::SyslinuxC32 : BootFileNeed::Kind::Grub4dosGrldr, file, rel);
		if (allCached()) {
			logInfo(QStringLiteral("Will reuse '%1/%2' for %3 installation").arg(bootFilesCacheDir(), rel, sl ? "Syslinux" : "Grub4DOS"));
			return plan;
		}
		const QString prog = sl ? "Syslinux v5.0" : "Grub4DOS 0.4";
		const QString prog2 = sl ? "Syslinux v5+" : "Grub4DOS";
		plan.title = QObject::tr("%1 download required").arg(file);
		plan.question = QObject::tr(
			"%1 or later requires a '%2' file to be installed.\nBecause this file is more than 100 KB in size, "
			"and always present on %3 ISO images, it is not embedded in isoLX.\n\nisoLX can download the missing "
			"file for you:\n- Select 'Yes' to download the file\n- Select 'No' if you will manually copy this "
			"file on the drive later\n\nNote: The file will be downloaded in the application's directory and will "
			"be reused automatically if present.").arg(prog, file, prog2);
		plan.onDecline = BootFilesPlan::OnDecline::Continue;
		plan.failIsFatal = true;
	}
	return plan;
}

}  // namespace isolx
