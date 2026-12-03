/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2025 Pete Batard (Rufus iso.c, extraction loops)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * Read-only access to ISO9660 (Joliet, Rock Ridge) and UDF images through the
 * bundled libcdio. As in Rufus, UDF is tried first, then ISO9660.
 */
#pragma once

#include <QByteArray>
#include <QString>
#include <cstdint>
#include <functional>

typedef struct _iso9660_s iso9660_t;
typedef struct udf_s udf_t;

namespace isolx {

class IsoReader {
public:
	struct Entry {
		QString dir;            // parent directory, "" for root, else "/boot/grub"
		QString name;           // base name
		QString path() const { return dir + "/" + name; }
		bool isDir = false;
		bool isSymlink = false;
		QString symlinkTarget;  // Rock Ridge / UDF symlink target, if known
		uint64_t size = 0;
		bool deepDirectory = false;  // Rock Ridge relocated directory ("PL" entry)
	};
	// Chunk sink for readFile(): return false to abort
	using Sink = std::function<bool(const uint8_t* data, size_t len)>;
	// Visitor for walk(). 'read' reads the current file's data; it is only valid
	// during the call. Return false to stop the walk.
	using Visitor = std::function<bool(const Entry& e, const std::function<bool(const Sink&)>& read)>;

	IsoReader() = default;
	~IsoReader();
	IsoReader(const IsoReader&) = delete;
	IsoReader& operator=(const IsoReader&) = delete;

	// Open an image. preferIso9660 skips UDF (used to cross-check sizes).
	bool open(const QString& path, bool preferIso9660 = false);
	void close();
	bool isOpen() const { return m_iso || m_udf; }
	bool isUdf() const { return m_udf != nullptr; }
	QString label() const { return m_label; }
	QString lastError() const { return m_error; }

	// Depth-first walk. Directories are visited before their content.
	bool walk(const Visitor& visitor);
	// Random access to a file: 'path' is relative to the root ("sources/install.wim").
	// Used to read the index of a WIM without extracting it (Rufus does this with
	// wimlib's "image.iso|path" support).
	bool readRange(const QString& path, uint64_t offset, size_t len, QByteArray* out);
	// Size of a file, or -1 if it doesn't exist
	int64_t fileSize(const QString& path);

	// Call from a visitor on a directory entry: do not descend into it.
	void skipChildren() { m_skipChildren = true; }

	static constexpr size_t BUFFER_SIZE = 64 * 2048;  // ISO_BUFFER_SIZE in Rufus

private:
	bool walkUdf(void* dirent, const QString& path, const Visitor& visitor);
	bool walkIso(const QString& path, const Visitor& visitor, int depth);

	iso9660_t* m_iso = nullptr;
	udf_t* m_udf = nullptr;
	uint8_t m_joliet = 0;
	QString m_label;
	QString m_error;
	bool m_stop = false;
	bool m_skipChildren = false;
};

}  // namespace isolx
