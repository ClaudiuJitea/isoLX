/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "VirtualDisk.h"

#include <QDateTime>
#include <QTimeZone>
#include <QUuid>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace isolx {

namespace {

constexpr uint64_t KB64 = 64 * 1024;
constexpr uint64_t MB1 = 1024 * 1024;
constexpr uint32_t kVhdUnallocated = 0xFFFFFFFF;

// VHDX payload block states
constexpr uint64_t PAYLOAD_BLOCK_NOT_PRESENT = 0;
constexpr uint64_t PAYLOAD_BLOCK_ZERO = 2;
constexpr uint64_t PAYLOAD_BLOCK_FULLY_PRESENT = 6;
constexpr uint64_t PAYLOAD_BLOCK_PARTIALLY_PRESENT = 7;

// VHDX metadata item flags
constexpr uint32_t META_IS_VIRTUAL_DISK = 0x02;
constexpr uint32_t META_IS_REQUIRED = 0x04;

const char* const kGuidBat = "{2DC27766-F623-4200-9D64-115E9BFD4A08}";
const char* const kGuidMetadata = "{8B7CA206-4790-4B9A-B8FE-575F050F886E}";
const char* const kGuidFileParameters = "{CAA16737-FA36-4D43-B3B6-33F0AA44E76B}";
const char* const kGuidVirtualDiskSize = "{2FA54224-CD1B-4876-B211-5DBED83BF4B8}";
const char* const kGuidVirtualDiskId = "{BECA12AB-B2E6-4523-93EF-C309E000C746}";
const char* const kGuidLogicalSectorSize = "{8141BF1D-A96F-4709-BA47-F233A8FAAB5F}";
const char* const kGuidPhysicalSectorSize = "{CDA348C7-445D-4471-9CC9-E9885251C556}";
const char* const kGuidParentLocator = "{A8D35F2D-B30B-454D-ABF7-D3D84834AB0C}";

uint16_t le16(const char* p) { return (uint16_t)((uint8_t)p[0] | ((uint8_t)p[1] << 8)); }
uint32_t le32(const char* p) { return (uint32_t)le16(p) | ((uint32_t)le16(p + 2) << 16); }
uint64_t le64(const char* p) { return (uint64_t)le32(p) | ((uint64_t)le32(p + 4) << 32); }
uint32_t be32(const char* p)
{
	return ((uint32_t)(uint8_t)p[0] << 24) | ((uint32_t)(uint8_t)p[1] << 16) | ((uint32_t)(uint8_t)p[2] << 8) | (uint8_t)p[3];
}
uint64_t be64(const char* p) { return ((uint64_t)be32(p) << 32) | be32(p + 4); }

void putLe16(char* p, uint16_t v) { p[0] = (char)v; p[1] = (char)(v >> 8); }
void putLe32(char* p, uint32_t v) { putLe16(p, (uint16_t)v); putLe16(p + 2, (uint16_t)(v >> 16)); }
void putLe64(char* p, uint64_t v) { putLe32(p, (uint32_t)v); putLe32(p + 4, (uint32_t)(v >> 32)); }
void putBe16(char* p, uint16_t v) { p[0] = (char)(v >> 8); p[1] = (char)v; }
void putBe32(char* p, uint32_t v) { putBe16(p, (uint16_t)(v >> 16)); putBe16(p + 2, (uint16_t)v); }
void putBe64(char* p, uint64_t v) { putBe32(p, (uint32_t)(v >> 32)); putBe32(p + 4, (uint32_t)v); }

// GUIDs in VHDX are stored the Windows way: the first three fields little endian
QByteArray guidBytes(const QUuid& u)
{
	QByteArray b(16, '\0');
	putLe32(b.data(), u.data1);
	putLe16(b.data() + 4, u.data2);
	putLe16(b.data() + 6, u.data3);
	memcpy(b.data() + 8, u.data4, 8);
	return b;
}
QByteArray guidBytes(const char* s) { return guidBytes(QUuid(QString::fromLatin1(s))); }

bool isZero(const char* p, size_t len)
{
	// Word at a time: blocks are large and usually aligned
	size_t i = 0;
	for (; i + 8 <= len; i += 8) {
		uint64_t v;
		memcpy(&v, p + i, 8);
		if (v)
			return false;
	}
	for (; i < len; i++)
		if (p[i])
			return false;
	return true;
}

// Checksum of a VHDX structure: CRC-32C with the checksum field (at 'at') zeroed
bool vhdxChecksumOk(const QByteArray& data, int at)
{
	QByteArray copy = data;
	const uint32_t stored = le32(copy.constData() + at);
	putLe32(copy.data() + at, 0);
	return crc32c(copy.constData(), (size_t)copy.size()) == stored;
}

void setVhdxChecksum(QByteArray* data, int at)
{
	putLe32(data->data() + at, 0);
	putLe32(data->data() + at, crc32c(data->constData(), (size_t)data->size()));
}

uint32_t vhdChecksum(const char* footer)
{
	uint32_t sum = 0;
	for (int i = 0; i < 512; i++)
		if (i < 64 || i >= 68)
			sum += (uint8_t)footer[i];
	return ~sum;
}

}  // namespace

uint32_t crc32c(const void* data, size_t len, uint32_t crc)
{
	static uint32_t table[256];
	static const bool init = [] {
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t c = i;
			for (int k = 0; k < 8; k++)
				c = (c & 1) ? (c >> 1) ^ 0x82F63B78u : c >> 1;
			table[i] = c;
		}
		return true;
	}();
	(void)init;
	const uint8_t* p = static_cast<const uint8_t*>(data);
	crc = ~crc;
	while (len--)
		crc = table[(crc ^ *p++) & 0xFF] ^ (crc >> 8);
	return ~crc;
}

// ------------------------------------------------------------------------ Reader

VirtualDiskReader::~VirtualDiskReader()
{
	close();
}

void VirtualDiskReader::close()
{
	if (m_fd >= 0)
		::close(m_fd);
	m_fd = -1;
	m_type = Type::None;
	m_size = 0;
	m_vhdBat.clear();
	m_vhdxBat.clear();
	m_cachedBitmapBlock = -1;
}

QString VirtualDiskReader::typeName() const
{
	switch (m_type) {
	case Type::VhdFixed: return QStringLiteral("fixed VHD");
	case Type::VhdDynamic: return QStringLiteral("dynamic VHD");
	case Type::Vhdx: return QStringLiteral("VHDX");
	default: return QString();
	}
}

bool VirtualDiskReader::preadAll(uint64_t off, void* buf, size_t len, QString* error)
{
	char* p = static_cast<char*>(buf);
	while (len > 0) {
		const ssize_t r = pread(m_fd, p, len, (off_t)off);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0) {
			*error = r < 0 ? QStringLiteral("Read error in the virtual disk: %1").arg(strerror(errno))
			               : QStringLiteral("The virtual disk is truncated");
			return false;
		}
		p += r;
		off += (uint64_t)r;
		len -= (size_t)r;
	}
	return true;
}

bool VirtualDiskReader::open(const QString& path, QString* error)
{
	close();
	error->clear();
	m_fd = ::open(path.toUtf8().constData(), O_RDONLY | O_CLOEXEC);
	if (m_fd < 0) {
		*error = QStringLiteral("Could not open '%1': %2").arg(path, strerror(errno));
		return false;
	}
	struct stat st;
	if (fstat(m_fd, &st) != 0 || st.st_size < 512) {
		close();
		return false;
	}
	m_fileSize = (uint64_t)st.st_size;
	char sig[8];
	QString ignored;
	bool ok = false;
	if (preadAll(0, sig, 8, &ignored) && memcmp(sig, "vhdxfile", 8) == 0)
		ok = openVhdx(error);
	else
		ok = openVhd(error);
	if (!ok) {
		const QString e = *error;
		close();
		*error = e;
	}
	return ok;
}

bool VirtualDiskReader::openVhd(QString* error)
{
	QByteArray footer(512, '\0');
	if (!preadAll(m_fileSize - 512, footer.data(), 512, error))
		return false;
	if (!footer.startsWith("conectix")) {
		// Dynamic disks also have a copy of the footer at the start
		if (!preadAll(0, footer.data(), 512, error) || !footer.startsWith("conectix")) {
			error->clear();
			return false;
		}
	}
	const char* f = footer.constData();
	const uint32_t diskType = be32(f + 60);
	m_size = be64(f + 48);
	if (vhdChecksum(f) != be32(f + 64))
		*error = "VHD footer checksum mismatch";  // informational only: the image is still read
	if (diskType == 2) {
		m_type = Type::VhdFixed;
		if (m_size + 511 > m_fileSize) {
			*error = "The fixed VHD is shorter than the size given in its footer";
			return false;
		}
		error->clear();
		return true;
	}
	if (diskType == 4) {
		*error = "Differencing VHDs are not supported: merge the disk into its parent first";
		return false;
	}
	if (diskType != 3) {
		*error = QStringLiteral("Unknown VHD disk type %1").arg(diskType);
		return false;
	}
	m_type = Type::VhdDynamic;
	const uint64_t hdrOffset = be64(f + 16);
	QByteArray hdr(1024, '\0');
	if (hdrOffset + 1024 > m_fileSize || !preadAll(hdrOffset, hdr.data(), 1024, error) || !hdr.startsWith("cxsparse")) {
		*error = "The dynamic VHD header is missing or damaged";
		return false;
	}
	const uint64_t tableOffset = be64(hdr.constData() + 16);
	const uint32_t maxEntries = be32(hdr.constData() + 28);
	m_blockSize = be32(hdr.constData() + 32);
	if (m_blockSize < 512 || (m_blockSize & (m_blockSize - 1)) != 0 || m_blockSize > 256 * MB1) {
		*error = QStringLiteral("Unsupported VHD block size %1").arg(m_blockSize);
		return false;
	}
	const uint64_t blocks = (m_size + m_blockSize - 1) / m_blockSize;
	if (blocks > maxEntries || tableOffset + (uint64_t)maxEntries * 4 > m_fileSize) {
		*error = "The VHD block allocation table is damaged";
		return false;
	}
	QByteArray bat((int)(blocks * 4), '\0');
	if (!preadAll(tableOffset, bat.data(), (size_t)bat.size(), error))
		return false;
	m_vhdBat.resize(blocks);
	for (uint64_t i = 0; i < blocks; i++)
		m_vhdBat[i] = be32(bat.constData() + i * 4);
	// One bit per sector, padded to a sector
	m_vhdBitmapSize = ((m_blockSize / 512 / 8) + 511) / 512 * 512;
	error->clear();
	return true;
}

bool VirtualDiskReader::openVhdx(QString* error)
{
	// Headers: the valid one with the highest sequence number is current
	QByteArray best;
	uint64_t bestSeq = 0;
	for (uint64_t off : { 1 * KB64, 2 * KB64 }) {
		QByteArray h(4096, '\0');
		QString e;
		if (!preadAll(off, h.data(), 4096, &e) || !h.startsWith("head") || !vhdxChecksumOk(h, 4))
			continue;
		const uint64_t seq = le64(h.constData() + 8);
		if (best.isEmpty() || seq > bestSeq) {
			best = h;
			bestSeq = seq;
		}
	}
	if (best.isEmpty()) {
		*error = "The VHDX headers are damaged";
		return false;
	}
	if (le16(best.constData() + 66) != 1) {
		*error = QStringLiteral("Unsupported VHDX version %1").arg(le16(best.constData() + 66));
		return false;
	}
	if (best.mid(48, 16) != QByteArray(16, '\0')) {
		*error = "This VHDX was not closed cleanly and its log must be replayed first. "
		         "Attach it once in Windows or Hyper-V, or convert it with 'qemu-img convert'.";
		return false;
	}
	// Region table
	QByteArray rt;
	for (uint64_t off : { 3 * KB64, 4 * KB64 }) {
		QByteArray t(KB64, '\0');
		QString e;
		if (preadAll(off, t.data(), KB64, &e) && t.startsWith("regi") && vhdxChecksumOk(t, 4)) {
			rt = t;
			break;
		}
	}
	if (rt.isEmpty()) {
		*error = "The VHDX region table is damaged";
		return false;
	}
	const uint32_t regions = le32(rt.constData() + 8);
	if (regions > 2047) {
		*error = "The VHDX region table is damaged";
		return false;
	}
	uint64_t batOff = 0, batLen = 0, metaOff = 0, metaLen = 0;
	const QByteArray gBat = guidBytes(kGuidBat), gMeta = guidBytes(kGuidMetadata);
	for (uint32_t i = 0; i < regions; i++) {
		const char* e = rt.constData() + 16 + i * 32;
		const QByteArray g(e, 16);
		if (g == gBat) {
			batOff = le64(e + 16);
			batLen = le32(e + 24);
		} else if (g == gMeta) {
			metaOff = le64(e + 16);
			metaLen = le32(e + 24);
		} else if (le32(e + 28) & 1) {
			*error = "This VHDX uses a required feature that isoLX does not know";
			return false;
		}
	}
	if (!batOff || !metaOff || metaLen < KB64 || metaOff + metaLen > m_fileSize || batOff + batLen > m_fileSize) {
		*error = "The VHDX regions are missing or damaged";
		return false;
	}
	// Metadata
	QByteArray meta((int)metaLen, '\0');
	if (!preadAll(metaOff, meta.data(), metaLen, error))
		return false;
	if (!meta.startsWith("metadata")) {
		*error = "The VHDX metadata is damaged";
		return false;
	}
	const uint16_t entries = le16(meta.constData() + 10);
	uint32_t logicalSector = 0;
	bool hasParams = false;
	for (uint16_t i = 0; i < entries && 32 + (i + 1) * 32 <= (int)meta.size(); i++) {
		const char* e = meta.constData() + 32 + i * 32;
		const QByteArray id(e, 16);
		const uint32_t off = le32(e + 16), len = le32(e + 20), flags = le32(e + 24);
		if ((uint64_t)off + len > metaLen) {
			*error = "The VHDX metadata is damaged";
			return false;
		}
		const char* item = meta.constData() + off;
		if (id == guidBytes(kGuidFileParameters) && len >= 8) {
			m_blockSize = le32(item);
			hasParams = true;
			if (le32(item + 4) & 2) {
				*error = "Differencing VHDX disks are not supported: merge the disk into its parent first";
				return false;
			}
		} else if (id == guidBytes(kGuidVirtualDiskSize) && len >= 8) {
			m_size = le64(item);
		} else if (id == guidBytes(kGuidLogicalSectorSize) && len >= 4) {
			logicalSector = le32(item);
		} else if (id == guidBytes(kGuidParentLocator)) {
			*error = "Differencing VHDX disks are not supported: merge the disk into its parent first";
			return false;
		} else if ((flags & META_IS_REQUIRED) && id != guidBytes(kGuidVirtualDiskId) &&
		           id != guidBytes(kGuidPhysicalSectorSize)) {
			*error = "This VHDX uses required metadata that isoLX does not know";
			return false;
		}
	}
	if (!hasParams || m_size == 0 || (logicalSector != 512 && logicalSector != 4096) || m_blockSize < MB1 ||
	    m_blockSize > 256 * MB1 || (m_blockSize & (m_blockSize - 1)) != 0) {
		*error = "The VHDX metadata is incomplete or invalid";
		return false;
	}
	m_chunkRatio = ((uint64_t)1 << 23) * logicalSector / m_blockSize;
	const uint64_t payloadBlocks = (m_size + m_blockSize - 1) / m_blockSize;
	const uint64_t total = payloadBlocks + (payloadBlocks - 1) / m_chunkRatio;
	if (total * 8 > batLen) {
		*error = "The VHDX block allocation table is too small";
		return false;
	}
	QByteArray bat((int)(total * 8), '\0');
	if (!preadAll(batOff, bat.data(), (size_t)bat.size(), error))
		return false;
	m_vhdxBat.resize(total);
	for (uint64_t i = 0; i < total; i++)
		m_vhdxBat[i] = le64(bat.constData() + i * 8);
	m_type = Type::Vhdx;
	return true;
}

bool VirtualDiskReader::readVhdBlock(uint64_t block, uint32_t inBlock, char* out, size_t len, QString* error)
{
	const uint32_t sector = m_vhdBat[block];
	if (sector == kVhdUnallocated) {
		memset(out, 0, len);
		return true;
	}
	const uint64_t base = (uint64_t)sector * 512;
	if (m_cachedBitmapBlock != (int64_t)block) {
		m_cachedBitmap.resize((int)m_vhdBitmapSize);
		if (!preadAll(base, m_cachedBitmap.data(), m_vhdBitmapSize, error))
			return false;
		m_cachedBitmapBlock = (int64_t)block;
	}
	if (!preadAll(base + m_vhdBitmapSize + inBlock, out, len, error))
		return false;
	// Sectors whose bit is clear were never written: they read as zeros
	const char* bm = m_cachedBitmap.constData();
	for (uint64_t s = inBlock / 512; s * 512 < (uint64_t)inBlock + len; s++) {
		if (bm[s / 8] & (0x80 >> (s % 8)))
			continue;
		const uint64_t from = std::max<uint64_t>(s * 512, inBlock);
		const uint64_t to = std::min<uint64_t>((s + 1) * 512, (uint64_t)inBlock + len);
		memset(out + (from - inBlock), 0, (size_t)(to - from));
	}
	return true;
}

bool VirtualDiskReader::readVhdxBlock(uint64_t block, uint32_t inBlock, char* out, size_t len, QString* error)
{
	const uint64_t e = m_vhdxBat[block + block / m_chunkRatio];
	const uint64_t state = e & 7;
	if (state == PAYLOAD_BLOCK_FULLY_PRESENT)
		return preadAll((e >> 20) * MB1 + inBlock, out, len, error);
	if (state == PAYLOAD_BLOCK_PARTIALLY_PRESENT) {
		*error = "Partially present VHDX blocks (differencing disks) are not supported";
		return false;
	}
	memset(out, 0, len);
	return true;
}

bool VirtualDiskReader::read(uint64_t offset, void* buf, size_t len, QString* error)
{
	if (offset + len > m_size) {
		*error = "Read past the end of the virtual disk";
		return false;
	}
	char* out = static_cast<char*>(buf);
	if (m_type == Type::VhdFixed)
		return preadAll(offset, out, len, error);
	while (len > 0) {
		const uint64_t block = offset / m_blockSize;
		const uint32_t inBlock = (uint32_t)(offset % m_blockSize);
		const size_t n = std::min<size_t>(len, m_blockSize - inBlock);
		const bool ok = m_type == Type::VhdDynamic ? readVhdBlock(block, inBlock, out, n, error)
		                                           : readVhdxBlock(block, inBlock, out, n, error);
		if (!ok)
			return false;
		out += n;
		offset += n;
		len -= n;
	}
	return true;
}

// ------------------------------------------------------------------------ VHD footer

QByteArray makeVhdFixedFooter(uint64_t size)
{
	QByteArray footer(512, '\0');
	char* f = footer.data();
	memcpy(f, "conectix", 8);
	putBe32(f + 8, 2);                     // features: reserved bit, always set
	putBe32(f + 12, 0x00010000);           // format version 1.0
	putBe64(f + 16, ~(uint64_t)0);         // no dynamic header
	const qint64 epoch2000 = QDateTime(QDate(2000, 1, 1), QTime(0, 0), QTimeZone::utc()).toSecsSinceEpoch();
	putBe32(f + 24, (uint32_t)(QDateTime::currentSecsSinceEpoch() - epoch2000));
	// Creator "win ": readers such as qemu then take the size field as the disk size
	// instead of rounding it down to the CHS geometry, which is what Windows does too.
	memcpy(f + 28, "win ", 4);
	putBe32(f + 32, 0x000A0000);
	memcpy(f + 36, "Wi2k", 4);
	putBe64(f + 40, size);
	putBe64(f + 48, size);
	// CHS geometry, as computed in the specification's appendix
	uint64_t total = size / 512;
	uint32_t spt, heads, cth;
	if (total > 65535ull * 16 * 255)
		total = 65535ull * 16 * 255;
	if (total >= 65535ull * 16 * 63) {
		spt = 255;
		heads = 16;
		cth = (uint32_t)(total / spt);
	} else {
		spt = 17;
		cth = (uint32_t)(total / spt);
		heads = (cth + 1023) / 1024;
		if (heads < 4)
			heads = 4;
		if (cth >= heads * 1024 || heads > 16) {
			spt = 31;
			heads = 16;
			cth = (uint32_t)(total / spt);
		}
		if (cth >= heads * 1024) {
			spt = 63;
			heads = 16;
			cth = (uint32_t)(total / spt);
		}
	}
	putBe16(f + 56, (uint16_t)(cth / heads));
	f[58] = (char)heads;
	f[59] = (char)spt;
	putBe32(f + 60, 2);                    // fixed disk
	const QByteArray uuid = QUuid::createUuid().toRfc4122();
	memcpy(f + 68, uuid.constData(), 16);
	putBe32(f + 64, vhdChecksum(f));
	return footer;
}

// ------------------------------------------------------------------------ VHDX writer

bool VhdxWriter::pwriteAll(uint64_t off, const void* data, size_t len, QString* error)
{
	const char* p = static_cast<const char*>(data);
	while (len > 0) {
		const ssize_t w = pwrite(m_fd, p, len, (off_t)off);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0) {
			*error = QStringLiteral("Could not write the image: %1").arg(strerror(w < 0 ? errno : ENOSPC));
			return false;
		}
		p += w;
		off += (uint64_t)w;
		len -= (size_t)w;
	}
	return true;
}

bool VhdxWriter::create(int fd, uint64_t diskSize, uint32_t physicalSectorSize, QString* error)
{
	m_fd = fd;
	m_diskSize = diskSize;
	m_stored = 0;
	m_nextBlock = 0;
	if (diskSize == 0 || diskSize % 512) {
		*error = "The disk size must be a multiple of 512";
		return false;
	}
	constexpr uint32_t logicalSector = 512;
	m_chunkRatio = ((uint64_t)1 << 23) * logicalSector / kBlockSize;
	m_payloadBlocks = (diskSize + kBlockSize - 1) / kBlockSize;
	const uint64_t totalBat = m_payloadBlocks + (m_payloadBlocks - 1) / m_chunkRatio;
	m_bat.assign(totalBat, PAYLOAD_BLOCK_NOT_PRESENT);

	// Layout (as qemu and Windows do it): identifier, 2 headers, 2 region tables,
	// then 1 MB each for the log and the metadata, then the BAT, then the blocks
	const uint64_t logOffset = 1 * MB1, logLength = 1 * MB1;
	const uint64_t metaOffset = 2 * MB1, metaLength = 1 * MB1;
	m_batOffset = 3 * MB1;
	const uint64_t batLength = (totalBat * 8 + MB1 - 1) / MB1 * MB1;
	m_nextFileOffset = m_batOffset + batLength;

	// File type identifier
	QByteArray ident(KB64, '\0');
	memcpy(ident.data(), "vhdxfile", 8);
	const QString creator = QStringLiteral("isoLX %1").arg(ISOLX_VERSION);
	for (int i = 0; i < creator.size() && i < 255; i++)
		putLe16(ident.data() + 8 + i * 2, creator.at(i).unicode());
	if (!pwriteAll(0, ident.constData(), (size_t)ident.size(), error))
		return false;

	// Headers
	const QByteArray fileWrite = guidBytes(QUuid::createUuid()), dataWrite = guidBytes(QUuid::createUuid());
	for (int i = 0; i < 2; i++) {
		QByteArray h(4096, '\0');
		memcpy(h.data(), "head", 4);
		putLe64(h.data() + 8, (uint64_t)i + 1);
		memcpy(h.data() + 16, fileWrite.constData(), 16);
		memcpy(h.data() + 32, dataWrite.constData(), 16);
		// LogGuid stays zero: nothing to replay
		putLe16(h.data() + 64, 0);
		putLe16(h.data() + 66, 1);
		putLe32(h.data() + 68, (uint32_t)logLength);
		putLe64(h.data() + 72, logOffset);
		setVhdxChecksum(&h, 4);
		if (!pwriteAll((uint64_t)(i + 1) * KB64, h.constData(), 4096, error))
			return false;
	}

	// Region tables
	QByteArray rt(KB64, '\0');
	memcpy(rt.data(), "regi", 4);
	putLe32(rt.data() + 8, 2);
	auto region = [&rt](int i, const char* guid, uint64_t off, uint64_t len) {
		char* e = rt.data() + 16 + i * 32;
		memcpy(e, guidBytes(guid).constData(), 16);
		putLe64(e + 16, off);
		putLe32(e + 24, (uint32_t)len);
		putLe32(e + 28, 1);  // required
	};
	region(0, kGuidBat, m_batOffset, batLength);
	region(1, kGuidMetadata, metaOffset, metaLength);
	setVhdxChecksum(&rt, 4);
	if (!pwriteAll(3 * KB64, rt.constData(), KB64, error) || !pwriteAll(4 * KB64, rt.constData(), KB64, error))
		return false;

	// Log (empty)
	QByteArray zeros(MB1, '\0');
	if (!pwriteAll(logOffset, zeros.constData(), MB1, error))
		return false;

	// Metadata: table, then the items from 64 KB on
	QByteArray meta(MB1, '\0');
	memcpy(meta.data(), "metadata", 8);
	int n = 0;
	uint32_t itemOff = KB64;
	auto item = [&](const char* guid, const QByteArray& value, uint32_t flags) {
		char* e = meta.data() + 32 + n * 32;
		memcpy(e, guidBytes(guid).constData(), 16);
		putLe32(e + 16, itemOff);
		putLe32(e + 20, (uint32_t)value.size());
		putLe32(e + 24, flags);
		memcpy(meta.data() + itemOff, value.constData(), (size_t)value.size());
		itemOff += (uint32_t)((value.size() + 7) / 8 * 8);
		n++;
	};
	QByteArray v(8, '\0');
	putLe32(v.data(), kBlockSize);
	putLe32(v.data() + 4, 0);  // not "leave blocks allocated", no parent
	item(kGuidFileParameters, v, META_IS_REQUIRED);
	putLe64(v.data(), diskSize);
	item(kGuidVirtualDiskSize, v, META_IS_VIRTUAL_DISK | META_IS_REQUIRED);
	item(kGuidVirtualDiskId, guidBytes(QUuid::createUuid()), META_IS_VIRTUAL_DISK | META_IS_REQUIRED);
	QByteArray s(4, '\0');
	putLe32(s.data(), logicalSector);
	item(kGuidLogicalSectorSize, s, META_IS_VIRTUAL_DISK | META_IS_REQUIRED);
	putLe32(s.data(), physicalSectorSize == 4096 ? 4096 : 512);
	item(kGuidPhysicalSectorSize, s, META_IS_VIRTUAL_DISK | META_IS_REQUIRED);
	putLe16(meta.data() + 10, (uint16_t)n);
	return pwriteAll(metaOffset, meta.constData(), MB1, error);
}

bool VhdxWriter::writeBlock(const char* data, size_t len, QString* error)
{
	if (m_nextBlock >= m_payloadBlocks || len > kBlockSize) {
		*error = "VHDX: more data than the disk size";
		return false;
	}
	const uint64_t idx = m_nextBlock + m_nextBlock / m_chunkRatio;
	if (isZero(data, len)) {
		m_bat[idx] = PAYLOAD_BLOCK_ZERO;
	} else {
		if (!pwriteAll(m_nextFileOffset, data, len, error))
			return false;
		m_bat[idx] = PAYLOAD_BLOCK_FULLY_PRESENT | ((m_nextFileOffset / MB1) << 20);
		m_nextFileOffset += kBlockSize;  // a short last block still owns a full block
		m_stored++;
	}
	m_nextBlock++;
	return true;
}

bool VhdxWriter::finish(QString* error)
{
	if (m_nextBlock != m_payloadBlocks) {
		*error = "VHDX: the disk was not read to the end";
		return false;
	}
	QByteArray bat((int)(m_bat.size() * 8), '\0');
	for (size_t i = 0; i < m_bat.size(); i++)
		putLe64(bat.data() + i * 8, m_bat[i]);
	if (!pwriteAll(m_batOffset, bat.constData(), (size_t)bat.size(), error))
		return false;
	if (ftruncate(m_fd, (off_t)m_nextFileOffset) != 0) {
		*error = QStringLiteral("Could not set the image size: %1").arg(strerror(errno));
		return false;
	}
	return true;
}

}  // namespace isolx
