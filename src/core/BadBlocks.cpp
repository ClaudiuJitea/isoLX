/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 1992-1994 Remy Card, Theodore Ts'o and others (e2fsprogs badblocks.c)
 * Copyright © 2011-2026 Pete Batard (Rufus badblocks.c)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "BadBlocks.h"

#include <QElapsedTimer>
#include <QRandomGenerator>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <set>

namespace isolx {

namespace {

// Rufus's BADBLOCK_PATTERN_* (rufus.h)
const unsigned int kPatterns[kBadBlocksTypes][4] = {
	{ 0x55, 0x00, 0x00, 0x00 },             // 1 pass
	{ 0x55, 0xaa, 0x00, 0x00 },             // 2 passes
	{ 0x00, 0xff, 0x55, 0xaa },             // SLC
	{ 0x00, 0xff, 0x33, 0xcc },             // MLC
	{ 0x00, 0xff, 0x1c71c7, 0xe38e38 },     // TLC
};
const char* const kFlashType[] = { "SLC", "MLC", "TLC" };
const char kPrefix[] = "Bad Blocks: ";

enum ErrorType { READ_ERROR, WRITE_ERROR, CORRUPTION_ERROR };

struct AlignedBuffer {
	explicit AlignedBuffer(size_t size)
	{
		if (posix_memalign(&p, 4096, size) != 0)
			p = nullptr;
	}
	~AlignedBuffer() { free(p); }
	void* p = nullptr;
};

// Multi-byte patterns are written most significant byte first, repeated (pattern_fill)
void patternFill(unsigned char* buffer, unsigned int pattern, size_t n)
{
	unsigned char bpattern[sizeof(pattern)];
	unsigned int i;
	bpattern[0] = 0;
	for (i = 0; i < sizeof(bpattern); i++) {
		if (pattern == 0)
			break;
		bpattern[i] = pattern & 0xFF;
		pattern >>= 8;
	}
	const unsigned int nb = i ? (i - 1) : 0;
	i = nb;
	for (unsigned char* ptr = buffer; ptr < buffer + n; ptr++) {
		*ptr = bpattern[i];
		i = (i == 0) ? nb : i - 1;
	}
}

class Tester {
public:
	Tester(BadBlocksIo& io, const BadBlocksOptions& o, BadBlocksReport* r) : m_io(io), m_o(o), m_r(r) {}

	bool cancelled() const { return m_cancel; }

	void run(uint64_t lastBlock)
	{
		const int nbPasses = badBlocksPasses(m_o.type);
		const size_t bs = m_o.blockSize;
		const uint64_t atOnce = m_o.blocksAtOnce;
		AlignedBuffer mem(2 * atOnce * bs);
		if (!mem.p) {
			log(QStringLiteral("%1Error while allocating buffers").arg(kPrefix));
			m_cancel = true;
			return;
		}
		auto* buffer = static_cast<unsigned char*>(mem.p);
		unsigned char* readBuffer = buffer + atOnce * bs;
		log(QStringLiteral("%1Checking from block 0 to %2 (1 block = %3 KB)").arg(kPrefix).arg(lastBlock - 1).arg(bs / 1024));
		m_nrPattern = nbPasses;
		m_curPattern = 0;
		size_t idOffset = 0;

		for (int pat = 0; pat < nbPasses; pat++) {
			if (stop())
				return;
			const bool stamp = m_o.detectFakes && pat == 0;
			if (stamp) {
				// The block number is written at a random offset of every block during the
				// first pass, to detect "fake" drives (eg. 2 GB of flash sold as 16 GB)
				idOffset = (size_t)QRandomGenerator::global()->bounded((quint64)(bs - sizeof(uint64_t) + 1));
				idOffset &= ~(size_t)7;
				log(QStringLiteral("%1Using offset %2 for fake device check").arg(kPrefix).arg(idOffset));
			}
			const unsigned int pattern = kPatterns[m_o.type][pat];
			patternFill(buffer, pattern, atOnce * bs);
			m_curPattern++;
			auto stampIds = [&](uint64_t first) {
				if (!stamp)
					return;
				for (uint64_t i = 0; i < atOnce; i++) {
					const uint64_t id = first + i;
					memcpy(buffer + idOffset + i * bs, &id, sizeof(id));
				}
			};

			// Write pass
			log(QStringLiteral("%1Writing test pattern 0x%2").arg(kPrefix).arg(pattern, 2, 16, QLatin1Char('0')));
			m_write = true;
			m_numBlocks = lastBlock;
			m_current = 0;
			uint64_t tryout = atOnce, recover = UINT64_MAX;
			while (m_current < lastBlock) {
				if (stop())
					return;
				tryout = std::min(tryout, lastBlock - m_current);
				stampIds(m_current);
				const uint64_t got = m_io.writeBlocks(m_current, tryout, buffer);
				status();
				if (got == 0 && tryout == 1)
					output(m_current++, WRITE_ERROR);
				m_current += got;
				if (got != tryout) {
					// Retry one block at a time until we're past the failing area
					tryout = 1;
					if (recover == UINT64_MAX)
						recover = m_current - got + atOnce;
					continue;
				} else if (m_current == recover) {
					tryout = atOnce;
					recover = UINT64_MAX;
				}
			}
			m_io.flush();

			// Read and compare pass
			log(QStringLiteral("%1Reading and comparing").arg(kPrefix));
			m_write = false;
			m_current = 0;
			tryout = atOnce;
			recover = UINT64_MAX;
			while (m_current < lastBlock) {
				if (stop())
					return;
				tryout = std::min(tryout, lastBlock - m_current);
				stampIds(m_current);
				const uint64_t got = m_io.readBlocks(m_current, tryout, readBuffer);
				if (got == 0 && tryout == 1)
					output(m_current++, READ_ERROR);
				m_current += got;
				if (got != tryout) {
					tryout = 1;
					if (recover == UINT64_MAX)
						recover = m_current - got + atOnce;
					continue;
				} else if (m_current == recover) {
					tryout = atOnce;
					recover = UINT64_MAX;
				}
				for (uint64_t i = 0; i < got; i++)
					if (memcmp(readBuffer + i * bs, buffer + i * bs, bs) != 0)
						output(m_current + i - got, CORRUPTION_ERROR);
				status();
			}
		}
		status(true);
	}

private:
	void log(const QString& m) const
	{
		if (m_o.log)
			m_o.log(m);
	}

	bool stop()
	{
		if (m_cancel)
			return true;
		if (m_o.cancelled && m_o.cancelled()) {
			log(QStringLiteral("%1Interrupting at block %2").arg(kPrefix).arg(m_current));
			m_cancel = true;
		} else if (m_o.maxBadBlocks && m_r->bbCount >= m_o.maxBadBlocks) {
			log(QStringLiteral("%1Too many bad blocks, aborting test").arg(kPrefix));
			m_r->details << "Too many bad blocks, aborting test";
			m_r->aborted = true;
			m_cancel = true;
		}
		return m_cancel;
	}

	void output(uint64_t bad, ErrorType type)
	{
		if (!m_bad.insert(bad).second)
			return;
		log(QStringLiteral("%1%2").arg(kPrefix).arg(bad));
		m_r->details << QStringLiteral("Block %1: %2 error").arg(bad).arg(
			type == READ_ERROR ? "read" : (type == WRITE_ERROR ? "write" : "corruption"));
		if (type == READ_ERROR)
			m_r->readErrors++;
		else if (type == WRITE_ERROR)
			m_r->writeErrors++;
		else
			m_r->corruptionErrors++;
		m_r->bbCount++;
	}

	// print_status(), at most every 250 ms
	void status(bool force = false)
	{
		if (!m_o.progress || (!force && m_timer.isValid() && m_timer.elapsed() < 250))
			return;
		m_timer.start();
		double pct = m_numBlocks ? std::min(100.0, 100.0 * (double)m_current / (double)m_numBlocks) : 0.0;
		const QString text = QStringLiteral("Bad Blocks: %1 %2/%3 - %4% (%5/%6/%7 errors)")
			.arg(m_write ? "Write pass" : "Read pass").arg(m_curPattern).arg(m_nrPattern)
			.arg(pct, 0, 'f', 2).arg(m_r->readErrors).arg(m_r->writeErrors).arg(m_r->corruptionErrors);
		pct = pct / 2.0 + (m_write ? 0.0 : 50.0);
		m_o.progress(((m_curPattern - 1) * 100.0 + pct) / m_nrPattern, text);
	}

	BadBlocksIo& m_io;
	const BadBlocksOptions& m_o;
	BadBlocksReport* m_r;
	std::set<uint64_t> m_bad;
	bool m_cancel = false;
	bool m_write = true;
	int m_curPattern = 0, m_nrPattern = 1;
	uint64_t m_current = 0, m_numBlocks = 0;
	QElapsedTimer m_timer;
};

}  // namespace

int badBlocksPasses(int type)
{
	return type >= 2 ? 4 : type + 1;
}

QString badBlocksPassesName(int type)
{
	if (type <= 0)
		return QStringLiteral("1 pass");
	if (type == 1)
		return QStringLiteral("2 passes");
	return QStringLiteral("4 passes for %1").arg(kFlashType[std::min(type, 4) - 2]);
}

QString badBlocksPatternTip(int type)
{
	QStringList p;
	for (int i = 0; i < badBlocksPasses(type); i++)
		p << QStringLiteral("0x%1").arg(kPatterns[type][i], 2, 16, QLatin1Char('0')).toUpper().replace("0X", "0x");
	return QStringLiteral("Test pattern: %1").arg(p.join(", "));
}

bool badBlocks(BadBlocksIo& io, uint64_t diskSize, const BadBlocksOptions& opt, BadBlocksReport* report)
{
	*report = BadBlocksReport();
	if (opt.type < 0 || opt.type >= kBadBlocksTypes || opt.blockSize < 512 || opt.blocksAtOnce == 0)
		return false;
	const uint64_t lastBlock = diskSize / opt.blockSize;
	Tester t(io, opt, report);
	t.run(lastBlock);
	if (t.cancelled() && !report->aborted && report->bbCount == 0)
		return false;
	return true;
}

}  // namespace isolx
