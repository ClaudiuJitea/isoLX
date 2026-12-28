/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2025 Pete Batard (Rufus iso.c, extraction loops)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "core/IsoReader.h"
#include "core/Log.h"

#include <cdio/iso9660.h>
#include <cdio/logging.h>
#include <cdio/udf.h>

#include <sys/stat.h>
#include <vector>

namespace isolx {

namespace {

void cdioLogHandler(cdio_log_level_t level, const char* message)
{
	if (level >= CDIO_LOG_WARN || verbose())
		logInfo(QStringLiteral("libcdio: %1").arg(QString::fromUtf8(message).trimmed()));
}

struct CdioInit {
	CdioInit()
	{
		cdio_log_set_handler(cdioLogHandler);
		cdio_loglevel_default = CDIO_LOG_WARN;
	}
};

}  // namespace

IsoReader::~IsoReader()
{
	close();
}

void IsoReader::close()
{
	if (m_iso)
		iso9660_close(m_iso);
	if (m_udf)
		udf_close(m_udf);
	m_iso = nullptr;
	m_udf = nullptr;
	m_label.clear();
}

bool IsoReader::open(const QString& path, bool preferIso9660)
{
	static CdioInit init;
	close();
	const QByteArray p = path.toUtf8();

	if (!preferIso9660) {
		m_udf = udf_open(p.constData());
		if (m_udf) {
			udf_dirent_t* root = udf_get_root(m_udf, true, 0);
			if (root) {
				char vid[192] = {};
				if (udf_get_logical_volume_id(m_udf, vid, sizeof(vid)) > 0)
					m_label = QString::fromUtf8(vid).trimmed();
				udf_dirent_free(root);
				return true;
			}
			udf_close(m_udf);
			m_udf = nullptr;
		}
	}

	m_iso = iso9660_open_ext(p.constData(), ISO_EXTENSION_ALL);
	if (!m_iso) {
		m_error = QStringLiteral("'%1' is not an ISO9660 or UDF image").arg(path);
		return false;
	}
	m_joliet = iso9660_ifs_get_joliet_level(m_iso);
	char* vid = nullptr;
	if (iso9660_ifs_get_volume_id(m_iso, &vid) && vid) {
		m_label = QString::fromUtf8(vid).trimmed();
		free(vid);
	}
	return true;
}

bool IsoReader::walk(const Visitor& visitor)
{
	m_stop = false;
	if (m_udf) {
		udf_dirent_t* root = udf_get_root(m_udf, true, 0);
		if (!root) {
			m_error = QStringLiteral("Could not locate UDF root directory");
			return false;
		}
		return walkUdf(root, QString(), visitor);
	}
	if (m_iso)
		return walkIso(QString(), visitor, 0);
	return false;
}

bool IsoReader::walkUdf(void* d, const QString& path, const Visitor& visitor)
{
	udf_dirent_t* dirent = static_cast<udf_dirent_t*>(d);
	std::vector<uint8_t> buf(BUFFER_SIZE);
	bool ok = true;
	while ((dirent = udf_readdir(dirent)) != nullptr) {
		if (m_stop) {
			udf_dirent_free(dirent);
			return false;
		}
		const char* basename = udf_get_filename(dirent);
		if (!basename || !*basename)
			continue;
		Entry e;
		e.dir = path;
		e.name = QString::fromUtf8(basename);
		e.isDir = udf_is_dir(dirent);
		e.isSymlink = S_ISLNK(udf_get_posix_filemode(dirent));
		e.size = e.isDir ? 0 : udf_get_file_length(dirent);
		auto read = [&](const Sink& sink) -> bool {
			uint64_t remaining = e.size;
			while (remaining > 0) {
				size_t nb = (size_t)std::min<uint64_t>(BUFFER_SIZE / UDF_BLOCKSIZE,
					(remaining + UDF_BLOCKSIZE - 1) / UDF_BLOCKSIZE);
				ssize_t r = udf_read_block(dirent, buf.data(), nb);
				if (r <= 0) {
					m_error = QStringLiteral("Error reading UDF file %1").arg(e.path());
					return false;
				}
				size_t len = (size_t)std::min<uint64_t>(remaining, (uint64_t)r);
				if (!sink(buf.data(), len))
					return false;
				remaining -= len;
			}
			return true;
		};
		m_skipChildren = false;
		if (!visitor(e, read)) {
			m_stop = true;
			udf_dirent_free(dirent);
			return false;
		}
		if (e.isDir && !m_skipChildren) {
			udf_dirent_t* sub = udf_opendir(dirent);
			if (sub && !walkUdf(sub, e.path(), visitor)) {
				ok = false;
				udf_dirent_free(dirent);
				break;
			}
		}
	}
	return ok && !m_stop;
}

bool IsoReader::walkIso(const QString& path, const Visitor& visitor, int depth)
{
	if (depth > 64) {
		m_error = QStringLiteral("Directory tree too deep at %1").arg(path);
		return false;
	}
	CdioList_t* list = iso9660_ifs_readdir(m_iso, path.isEmpty() ? "/" : path.toUtf8().constData());
	if (!list) {
		m_error = QStringLiteral("Could not access directory %1").arg(path.isEmpty() ? "/" : path);
		return false;
	}
	std::vector<uint8_t> buf(BUFFER_SIZE);
	bool ok = true;
	CdioListNode_t* node;
	_CDIO_LIST_FOREACH(node, list) {
		if (m_stop) {
			ok = false;
			break;
		}
		iso9660_stat_t* st = static_cast<iso9660_stat_t*>(_cdio_list_node_data(node));
		if (strcmp(st->filename, ".") == 0 || strcmp(st->filename, "..") == 0)
			continue;
		Entry e;
		e.dir = path;
		if (st->rr.b3_rock == yep) {
			e.name = QString::fromUtf8(st->filename);
			const char* target = st->rr.psz_symlink;  // a copy: the structure is packed, and not aligned
			e.isSymlink = target != nullptr;
			if (e.isSymlink)
				e.symlinkTarget = QString::fromUtf8(target);
			e.deepDirectory = (st->rr.u_su_fields & ISO_ROCK_SUF_PL) != 0;
		} else {
			std::vector<char> translated(strlen(st->filename) + 1);
			iso9660_name_translate_ext(st->filename, translated.data(), m_joliet);
			e.name = QString::fromUtf8(translated.data());
		}
		e.isDir = st->type == iso9660_stat_s::_STAT_DIR;
		e.size = e.isDir ? 0 : st->total_size;
		const lsn_t lsn = st->lsn;
		auto read = [&](const Sink& sink) -> bool {
			uint64_t remaining = e.size;
			for (uint64_t i = 0; remaining > 0;) {
				long nb = (long)std::min<uint64_t>(BUFFER_SIZE / ISO_BLOCKSIZE,
					(remaining + ISO_BLOCKSIZE - 1) / ISO_BLOCKSIZE);
				if (iso9660_iso_seek_read(m_iso, buf.data(), lsn + (lsn_t)i, nb) != nb * ISO_BLOCKSIZE) {
					m_error = QStringLiteral("Error reading ISO9660 file %1 at LSN %2").arg(e.path()).arg(lsn + i);
					return false;
				}
				size_t len = (size_t)std::min<uint64_t>(remaining, BUFFER_SIZE);
				if (!sink(buf.data(), len))
					return false;
				remaining -= len;
				i += (uint64_t)nb;
			}
			return true;
		};
		m_skipChildren = false;
		if (!visitor(e, read)) {
			m_stop = true;
			ok = false;
			break;
		}
		if (e.isDir && !e.deepDirectory && !m_skipChildren && !walkIso(e.path(), visitor, depth + 1)) {
			ok = false;
			break;
		}
	}
	iso9660_filelist_free(list);
	return ok;
}

int64_t IsoReader::fileSize(const QString& rel)
{
	QString path = rel;
	while (path.startsWith('/'))
		path.remove(0, 1);
	const QByteArray p = path.toUtf8();
	if (m_udf) {
		udf_dirent_t* root = udf_get_root(m_udf, true, 0);
		if (!root)
			return -1;
		udf_dirent_t* f = udf_fopen(root, p.constData());
		udf_dirent_free(root);
		if (!f)
			return -1;
		const int64_t size = (int64_t)udf_get_file_length(f);
		udf_dirent_free(f);
		return size;
	}
	if (m_iso) {
		iso9660_stat_t* st = iso9660_ifs_stat_translate(m_iso, p.constData());
		if (!st)
			return -1;
		const int64_t size = (int64_t)st->total_size;
		iso9660_stat_free(st);
		return size;
	}
	return -1;
}

bool IsoReader::readRange(const QString& rel, uint64_t offset, size_t len, QByteArray* out)
{
	constexpr uint64_t BS = 2048;  // UDF_BLOCKSIZE == ISO_BLOCKSIZE
	QString path = rel;
	while (path.startsWith('/'))
		path.remove(0, 1);
	const QByteArray p = path.toUtf8();
	out->clear();
	if (len == 0)
		return true;
	const uint64_t first = offset / BS, last = (offset + len + BS - 1) / BS;
	QByteArray buf((qsizetype)((last - first) * BS), '\0');
	if (m_udf) {
		udf_dirent_t* root = udf_get_root(m_udf, true, 0);
		if (!root)
			return false;
		udf_dirent_t* f = udf_fopen(root, p.constData());
		udf_dirent_free(root);
		if (!f) {
			m_error = QStringLiteral("'%1' not found in the image").arg(rel);
			return false;
		}
		bool ok = offset + len <= udf_get_file_length(f) && udf_setpos(f, (off_t)(first * BS));
		// Reads may stop at extent boundaries: loop
		uint64_t got = 0;
		while (ok && got < (uint64_t)buf.size()) {
			const ssize_t r = udf_read_block(f, buf.data() + got, (size_t)((buf.size() - got) / BS));
			if (r <= 0)
				ok = false;
			else
				got += (uint64_t)r;
		}
		udf_dirent_free(f);
		if (!ok) {
			m_error = QStringLiteral("Could not read '%1' in the image").arg(rel);
			return false;
		}
	} else if (m_iso) {
		iso9660_stat_t* st = iso9660_ifs_stat_translate(m_iso, p.constData());
		if (!st) {
			m_error = QStringLiteral("'%1' not found in the image").arg(rel);
			return false;
		}
		// Multi-extent files are stored contiguously (see iso9660_stat_s)
		const bool ok = offset + len <= st->total_size &&
			iso9660_iso_seek_read(m_iso, buf.data(), st->lsn + (lsn_t)first, (long)(last - first)) == (long)buf.size();
		iso9660_stat_free(st);
		if (!ok) {
			m_error = QStringLiteral("Could not read '%1' in the image").arg(rel);
			return false;
		}
	} else {
		return false;
	}
	*out = buf.mid((qsizetype)(offset - first * BS), (qsizetype)len);
	return true;
}

}  // namespace isolx
