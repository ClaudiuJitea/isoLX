/*
 * isoLX: bootable USB drive creator for Linux
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * isolx-helper: the privileged part of isoLX. It is started by the GUI through
 * pkexec, reads one JSON job line on stdin and reports on stdout (see Protocol.h).
 */
#include "Protocol.h"
#include "Steps.h"

#include "core/Job.h"
#include "core/Log.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QJsonObject>

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <grp.h>
#include <pwd.h>
#include <sys/fsuid.h>
#include <cstdio>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>

using namespace isolx;

// Open a file with the permissions of the user who started isoLX, not root's, so the
// helper can't be used to read files that user can't read. Returns the descriptor or -1.
static int openAsUser(const QString& path, QString* error, int flags = O_RDONLY)
{
	const char* env = getenv("PKEXEC_UID");
	if (!env)
		env = getenv("SUDO_UID");
	uid_t uid = env ? (uid_t)strtoul(env, nullptr, 10) : 0;
	gid_t gid = 0;
	bool dropped = false;
	if (uid != 0) {
		struct passwd* pw = getpwuid(uid);
		if (!pw) {
			*error = "Unknown invoking user";
			return -1;
		}
		gid = pw->pw_gid;
		// Single threaded here: changing the groups affects nothing else
		if (initgroups(pw->pw_name, gid) != 0) {
			*error = QStringLiteral("initgroups failed: %1").arg(strerror(errno));
			return -1;
		}
		setfsgid(gid);
		setfsuid(uid);
		dropped = true;
	}
	// New files (saved images) belong to the user: the fsuid/fsgid are theirs here
	int fd = open(path.toUtf8().constData(), flags | O_CLOEXEC | O_NOCTTY, 0644);
	const int e = errno;
	if (dropped) {
		setfsuid(0);
		setfsgid(0);
		setgroups(0, nullptr);
	}
	if (fd < 0) {
		*error = QStringLiteral("Could not open '%1': %2").arg(path, strerror(e));
		return -1;
	}
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
		close(fd);
		*error = QStringLiteral("'%1' is not a regular file").arg(path);
		return -1;
	}
	return fd;
}

// The image stays open: the rest of the helper and its children use /proc/<pid>/fd/<n>
static bool openImageAsUser(const QString& path, QString* fdPath, QString* error)
{
	const int fd = openAsUser(path, error);
	if (fd < 0)
		return false;
	*fdPath = QStringLiteral("/proc/%1/fd/%2").arg(getpid()).arg(fd);
	return true;
}

// Small boot files (ldlinux.sys, core.img...), read whole
static bool readSmallFileAsUser(const QString& path, QByteArray* data, QString* error)
{
	if (path.isEmpty())
		return true;
	const int fd = openAsUser(path, error);
	if (fd < 0)
		return false;
	data->clear();
	char buf[65536];
	ssize_t r;
	while ((r = read(fd, buf, sizeof(buf))) > 0) {
		data->append(buf, (int)r);
		if (data->size() > 4 * 1024 * 1024) {
			close(fd);
			*error = QStringLiteral("'%1' is too large for a boot file").arg(path);
			return false;
		}
	}
	close(fd);
	if (r < 0) {
		*error = QStringLiteral("Could not read '%1': %2").arg(path, strerror(errno));
		return false;
	}
	proto::log(QStringLiteral("Boot file: %1 (%2 bytes)").arg(path).arg(data->size()));
	return true;
}

int main(int argc, char** argv)
{
	if (argc > 1 && (strcmp(argv[1], "--version") == 0)) {
		printf("isolx-helper %s\n", ISOLX_VERSION);
		return 0;
	}
	// Safe environment: pkexec already clears it, but the helper can also be run with sudo
	setenv("PATH", "/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin", 1);
	setenv("LC_ALL", "C.UTF-8", 1);
	unsetenv("LD_PRELOAD");
	umask(022);
	signal(SIGPIPE, SIG_IGN);

	QCoreApplication app(argc, argv);
	setLogSink([](const QString& m) { proto::log(m); });

	if (geteuid() != 0) {
		proto::done(false, "isolx-helper must run as root (it is normally started through pkexec)");
		return 1;
	}

	QByteArray line;
	if (!proto::readJobLine(&line)) {
		proto::done(false, "No job received");
		return 1;
	}
	QJsonParseError perr;
	const QJsonDocument doc = QJsonDocument::fromJson(line, &perr);
	Job job;
	QString error;
	if (!doc.isObject()) {
		proto::done(false, "Invalid job: " + perr.errorString());
		return 1;
	}
	if (!Job::fromJson(doc.object(), &job, &error)) {
		proto::done(false, "Invalid job: " + error);
		return 1;
	}
	setVerbose(job.verbose);
	if (job.mode == Job::Mode::SaveImage) {
		// Not O_TRUNC: the file is only emptied once the drive has been validated
		const int outFd = openAsUser(job.imagePath, &error, O_RDWR | O_CREAT | O_NOFOLLOW);
		if (outFd < 0) {
			proto::done(false, error);
			return 1;
		}
		proto::log(QStringLiteral("Image: %1").arg(job.imagePath));
		proto::startCancelWatcher();
		QElapsedTimer t;
		t.start();
		bool ok = runSave(job, outFd, &error);
		close(outFd);  // on failure the GUI (running as the user) deletes the partial image
		proto::log(QStringLiteral("Operation %1 after %2 s").arg(ok ? "completed" : "failed").arg(t.elapsed() / 1000));
		proto::done(ok, error);
		return ok ? 0 : 1;
	}
	if (!job.imagePath.isEmpty()) {
		const QString original = job.imagePath;
		job.originalImagePath = original;
		if (!openImageAsUser(original, &job.imagePath, &error)) {
			proto::done(false, error);
			return 1;
		}
		proto::log(QStringLiteral("Image: %1").arg(original));
	}
	BootFilesData files;
	if (!readSmallFileAsUser(job.ldlinuxSys, &files.ldlinuxSys, &error) ||
	    !readSmallFileAsUser(job.ldlinuxBss, &files.ldlinuxBss, &error) ||
	    !readSmallFileAsUser(job.ldlinuxC32, &files.ldlinuxC32, &error) ||
	    !readSmallFileAsUser(job.grub2Core, &files.grub2Core, &error) ||
	    !readSmallFileAsUser(job.grldr, &files.grldr, &error)) {
		proto::done(false, error);
		return 1;
	}
	proto::startCancelWatcher();

	QElapsedTimer t;
	t.start();
	const bool ok = runJob(job, files, &error);
	proto::log(QStringLiteral("Operation %1 after %2 s").arg(ok ? "completed" : "failed").arg(t.elapsed() / 1000));
	proto::done(ok, error);
	return ok ? 0 : 1;
}
