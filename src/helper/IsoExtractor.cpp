/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2011-2025 Pete Batard (Rufus iso.c: ExtractISO, iso_extract_files)
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "IsoExtractor.h"
#include "Protocol.h"

#include "core/IsoReader.h"
#include "core/Log.h"
#include "core/Types.h"
#include "core/Util.h"

#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace isolx {

namespace {

// Port of sanitize_filename(): characters FAT/exFAT/NTFS can't store. Names that would leave
// the directory ("..", "../x") are never valid, but a crafted image can hold them.
QString sanitize(const QString& name, int fs, bool* changed)
{
	static const QString bad = QStringLiteral("*?<>:|\"\\");
	QString out = name;
	out.replace('/', '_');
	out.replace(QChar(0), '_');
	if (!isExt(fs)) {
		for (QChar& c : out)
			if (bad.contains(c) || c.unicode() < 0x20)
				c = '_';
		// Trailing dots and spaces are not allowed on FAT/NTFS
		while (out.endsWith('.') || out.endsWith(' '))
			out.chop(1);
	}
	if (out.isEmpty() || out == "." || out == "..")
		out = "_";
	*changed = out != name;
	return out;
}

bool supportsSymlinks(int fs)
{
	return isExt(fs) || fs == FS_NTFS;
}

// Whether a link in a directory 'depth' levels below the root can only lead inside the root.
// The ".." must come first: they then go through real directories. Links that follow this rule
// can be chained without ever leaving the root.
bool linkStaysInside(const QString& target, int depth)
{
	if (target.startsWith('/'))
		return false;
	bool leading = true;
	const QStringList parts = target.split('/', Qt::SkipEmptyParts);
	for (const QString& p : parts) {
		if (p == ".")
			continue;
		if (p != "..") {
			leading = false;
			continue;
		}
		if (!leading || --depth < 0)
			return false;
	}
	return true;
}

// Owns a file descriptor
class Fd {
public:
	explicit Fd(int fd = -1) : m_fd(fd) {}
	~Fd() { if (m_fd >= 0) ::close(m_fd); }
	Fd(const Fd&) = delete;
	Fd& operator=(const Fd&) = delete;
	void reset(int fd) { if (m_fd >= 0) ::close(m_fd); m_fd = fd; }
	int get() const { return m_fd; }

private:
	int m_fd;
};

// Opens the directory 'comps' below 'root' one component at a time and without following
// symbolic links, so that nothing the image contains can lead outside of the target.
// Missing directories are created, and *created is set. Returns -1 with errno on failure.
int openDirBelow(int root, const QStringList& comps, bool* created)
{
	int fd = fcntl(root, F_DUPFD_CLOEXEC, 0);
	for (const QString& c : comps) {
		if (fd < 0)
			return -1;
		const QByteArray name = c.toUtf8();
		int next = openat(fd, name.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
		if (next < 0 && errno == ENOENT && mkdirat(fd, name.constData(), 0755) == 0) {
			*created = true;
			next = openat(fd, name.constData(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
		}
		const int e = errno;
		::close(fd);
		errno = e;
		fd = next;
	}
	return fd;
}

}  // namespace

bool extractIso(const QString& image, const QString& destDir, int fs, uint64_t totalBytes,
                ExtractStats* stats, QString* error)
{
	ExtractOptions o;
	o.fs = fs;
	o.totalBytes = totalBytes;
	return extractIso(image, destDir, o, stats, error);
}

bool extractIso(const QString& image, const QString& destDir, const ExtractOptions& opts,
                ExtractStats* stats, QString* error)
{
	const int fs = opts.fs;
	const uint64_t totalBytes = opts.totalBytes;
	IsoReader iso;
	if (!iso.open(image)) {
		*error = iso.lastError();
		return false;
	}
	const Fd root(open(destDir.toUtf8().constData(), O_RDONLY | O_DIRECTORY | O_CLOEXEC));
	if (root.get() < 0) {
		*error = QStringLiteral("Could not open '%1': %2").arg(destDir, strerror(errno));
		return false;
	}
	// The directory of the last file: most files follow others of the same directory
	Fd dirFd;
	QStringList dirComps;
	proto::log(QStringLiteral("Extracting files from %1 image...").arg(iso.isUdf() ? "UDF" : "ISO9660"));
	proto::status("Copying ISO files...");
	QElapsedTimer lastReport;
	lastReport.start();
	QString failure;

	bool ok = iso.walk([&](const IsoReader::Entry& e, const std::function<bool(const IsoReader::Sink&)>& read) {
		if (proto::cancelled()) {
			failure = "Cancelled";
			return false;
		}
		if (e.deepDirectory)
			return true;
		bool changed = false;
		const QString relDir = e.dir;  // already sanitized parents are recreated below
		QString name = sanitize(e.name, fs, &changed);
		// Sanitize each component of the directory too
		QStringList comps = relDir.split('/', Qt::SkipEmptyParts);
		for (QString& c : comps) {
			bool ch;
			c = sanitize(c, fs, &ch);
		}
		const QString rel = (comps.isEmpty() ? QString() : "/" + comps.join('/')) + "/" + name;
		const QString full = destDir + rel;
		const QByteArray nameB = name.toUtf8();

		if (dirFd.get() < 0 || comps != dirComps) {
			// Some ISOs list files in directories that were never declared: create the parents
			bool created = false;
			dirFd.reset(openDirBelow(root.get(), comps, &created));
			dirComps = comps;
			if (dirFd.get() < 0) {
				failure = QStringLiteral("Could not create directory '%1': %2").arg("/" + comps.join('/'), strerror(errno));
				return false;
			}
			if (created)
				proto::log(QStringLiteral("WARNING: Directory '/%1' was improperly mastered on the source image").arg(comps.join('/')));
		}
		if (e.isDir) {
			struct stat st;
			if (mkdirat(dirFd.get(), nameB.constData(), 0755) < 0 &&
			    (errno != EEXIST || fstatat(dirFd.get(), nameB.constData(), &st, AT_SYMLINK_NOFOLLOW) != 0 ||
			     !S_ISDIR(st.st_mode))) {
				failure = QStringLiteral("Could not create directory '%1': %2").arg(rel, strerror(errno));
				return false;
			}
			return true;
		}
		if (changed)
			proto::log(QStringLiteral("  File name sanitized: '%1' -> '%2'").arg(e.path(), rel));
		// Rufus: an ldlinux.sys from the ISO root must not overwrite the one we install
		if (e.dir.isEmpty() && e.name.compare("ldlinux.sys", Qt::CaseInsensitive) == 0) {
			proto::log(QStringLiteral("Skipping '%1' file from ISO image").arg(e.name));
			stats->skipped++;
			return true;
		}
		if (e.isSymlink) {
			if (supportsSymlinks(fs) && !e.symlinkTarget.isEmpty() && !linkStaysInside(e.symlinkTarget, (int)comps.size())) {
				// Followed by root in the next steps, it could change files of this computer
				proto::log(QStringLiteral("  Ignoring symbolic link '%1' -> '%2': it leads outside of the image").arg(rel, e.symlinkTarget));
				stats->skipped++;
			} else if (supportsSymlinks(fs) && !e.symlinkTarget.isEmpty()) {
				if (symlinkat(e.symlinkTarget.toUtf8().constData(), dirFd.get(), nameB.constData()) < 0)
					proto::log(QStringLiteral("  Could not create symlink '%1': %2").arg(rel, strerror(errno)));
			} else {
				proto::log(QStringLiteral("  Ignoring symbolic link '%1' -> '%2'").arg(rel, e.symlinkTarget));
				stats->skipped++;
			}
			return true;
		}
		// Split a >4GB install.wim if the target file system is FAT (in place of copying it)
		const bool inSources = e.dir.compare("sources", Qt::CaseInsensitive) == 0 ||
			e.dir.endsWith("/sources", Qt::CaseInsensitive);
		if (isFat(fs) && opts.splitInstallWim && opts.splitWim && e.size >= opts.splitThreshold && inSources &&
		    (e.name.compare("install.wim", Qt::CaseInsensitive) == 0 || e.name.compare("install.esd", Qt::CaseInsensitive) == 0)) {
			const QString swm = full.left(full.size() - 3) + "swm";
			const uint64_t base = stats->bytes;
			auto onPct = [&](int pct) {
				proto::progressBytes(proto::OP_FILE_COPY, base + e.size * (uint64_t)pct / 100, totalBytes,
					QStringLiteral("Splitting: %1").arg(e.name));
			};
			if (!opts.splitWim(e.path(), swm, e.size, onPct, &failure))
				return false;
			stats->splitWims << swm.mid(destDir.size());
			stats->bytes += e.size;
			stats->files++;
			return true;
		}
		if (isFat(fs) && e.size >= 4 * GB) {
			failure = QStringLiteral("'%1' is larger than 4 GB and can't be stored on FAT32. Use NTFS or exFAT.").arg(e.path());
			return false;
		}
		if (verbose())
			proto::log(QStringLiteral("Extracting: %1 (%2)").arg(rel, formatSize(e.size)));

		constexpr int kCreate = O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC;
		int fd = openat(dirFd.get(), nameB.constData(), kCreate, 0644);
		if (fd < 0 && errno == ELOOP && unlinkat(dirFd.get(), nameB.constData(), 0) == 0)
			fd = openat(dirFd.get(), nameB.constData(), kCreate, 0644);  // replace the link, don't write through it
		if (fd < 0) {
			failure = QStringLiteral("Unable to create file '%1': %2").arg(rel, strerror(errno));
			return false;
		}
		// Reserve the space, against fragmentation. Not posix_fallocate(): on FAT and exFAT it
		// writes zeros over the whole file first. Not supported everywhere, and optional.
		if (e.size > 0)
			fallocate(fd, FALLOC_FL_KEEP_SIZE, 0, (off_t)e.size);
		QCryptographicHash md5(QCryptographicHash::Md5);
		auto writeAll = [&](const uint8_t* data, size_t len) {
			if (opts.computeMd5)
				md5.addData(QByteArray::fromRawData(reinterpret_cast<const char*>(data), (qsizetype)len));
			while (len > 0) {
				ssize_t w = write(fd, data, len);
				if (w < 0) {
					if (errno == EINTR)
						continue;
					failure = QStringLiteral("Error writing '%1': %2").arg(rel, strerror(errno));
					return false;
				}
				data += w;
				len -= (size_t)w;
				stats->bytes += (uint64_t)w;
			}
			if (lastReport.elapsed() > 250) {
				proto::progressBytes(proto::OP_FILE_COPY, stats->bytes, totalBytes,
					QStringLiteral("Copying ISO files: %1").arg(e.name));
				lastReport.restart();
			}
			return !proto::cancelled();
		};
		// Linux config files are patched in memory before they are written (fix_config)
		const ConfigProps props = configProps(e.dir, e.name);
		const bool patch = opts.patchConfigs && props.needsFix() && e.size <= 4 * MB;
		QByteArray content;
		bool writeOk;
		if (patch) {
			writeOk = read([&](const uint8_t* data, size_t len) {
				content.append(reinterpret_cast<const char*>(data), (qsizetype)len);
				return !proto::cancelled();
			});
			QStringList fixLog;
			if (writeOk && fixConfig(&content, props, opts.fix, &fixLog)) {
				proto::log(QStringLiteral("Patching: %1").arg(rel));
				for (const QString& l : fixLog)
					proto::log(l);
				stats->patched << rel;
			}
			if (writeOk) {
				writeOk = writeAll(reinterpret_cast<const uint8_t*>(content.constData()), (size_t)content.size());
				if (ftruncate(fd, (off_t)content.size()) < 0) {
					// It also releases the space reserved for a file that shrank
					failure = QStringLiteral("Error writing '%1': %2").arg(rel, strerror(errno));
					writeOk = false;
				}
			}
		} else {
			writeOk = read(writeAll);
		}
		if (close(fd) < 0 && writeOk) {
			failure = QStringLiteral("Error closing '%1': %2").arg(rel, strerror(errno));
			writeOk = false;
		}
		if (!writeOk) {
			if (failure.isEmpty())
				failure = proto::cancelled() ? QStringLiteral("Cancelled") : iso.lastError();
			return false;
		}
		stats->files++;
		if (opts.computeMd5)
			stats->md5.append({ rel, md5.result().toHex() });
		// Fix dual BIOS + EFI support for Tails and other ISOs: /efi/boot/isolinux.cfg is
		// duplicated as syslinux.cfg when the image has no EFI syslinux.cfg
		if (patch && props.isSyslinuxCfg && !opts.hasEfiSyslinux && e.dir.compare("/efi/boot", Qt::CaseInsensitive) == 0 &&
		    e.name.compare("isolinux.cfg", Qt::CaseInsensitive) == 0) {
			const QString dup = QFileInfo(full).path() + "/syslinux.cfg";
			QFile f(dup);
			if (!f.exists() && f.open(QIODevice::WriteOnly) && f.write(content) == content.size()) {
				proto::log(QStringLiteral("Duplicated %1 to %2").arg(rel, dup.mid(destDir.size())));
				if (opts.computeMd5)
					stats->md5.append({ dup.mid(destDir.size()), QCryptographicHash::hash(content, QCryptographicHash::Md5).toHex() });
			}
		}
		return true;
	});
	if (!ok) {
		*error = failure.isEmpty() ? iso.lastError() : failure;
		return false;
	}
	proto::progressBytes(proto::OP_FILE_COPY, totalBytes, totalBytes, "Copying ISO files: done");
	proto::log(QStringLiteral("Extracted %1 files (%2)%3").arg(stats->files).arg(formatSize(stats->bytes))
		.arg(stats->skipped ? QStringLiteral(", %1 skipped").arg(stats->skipped) : QString()));
	return true;
}

}  // namespace isolx
