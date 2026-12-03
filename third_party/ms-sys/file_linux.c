/******************************************************************
    Copyright (C) 2009  Henrik Carlqvist
    Modified for Rufus/Windows (C) 2011-2019  Pete Batard
    Modified for isoLX/Linux (C) 2026 isoLX contributors:
    sector I/O uses pread/pwrite on a file descriptor.

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.
******************************************************************/
#define _GNU_SOURCE
#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "file.h"
#include "isolx_bootrec.h"

extern unsigned long ulBytesPerSector;

static void (*log_fn)(const char*) = NULL;

void isolx_bootrec_set_log(void (*fn)(const char*))
{
	log_fn = fn;
}

/* Rufus's uprintf(), used by ms-sys and Syslinux */
void uprintf(const char* format, ...)
{
	char buf[1024];
	va_list ap;
	size_t n;

	va_start(ap, format);
	vsnprintf(buf, sizeof(buf), format, ap);
	va_end(ap);
	n = strlen(buf);
	while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == '\r'))
		buf[--n] = 0;
	if (log_fn != NULL)
		log_fn(buf);
	else
		fprintf(stderr, "%s\n", buf);
}

void isolx_fake_fd_init(FAKE_FD* fd, int fildes, uint64_t offset)
{
	fd->_handle = (void*)(intptr_t)fildes;
	fd->_offset = offset;
}

static int fd_of(void* handle)
{
	return (int)(intptr_t)handle;
}

static int full_pwrite(int fd, const uint8_t* buf, size_t len, uint64_t off)
{
	while (len > 0) {
		ssize_t w = pwrite(fd, buf, len, (off_t)off);
		if (w < 0 && errno == EINTR)
			continue;
		if (w <= 0)
			return 0;
		buf += w;
		len -= (size_t)w;
		off += (uint64_t)w;
	}
	return 1;
}

static int full_pread(int fd, uint8_t* buf, size_t len, uint64_t off)
{
	while (len > 0) {
		ssize_t r = pread(fd, buf, len, (off_t)off);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return 0;
		buf += r;
		len -= (size_t)r;
		off += (uint64_t)r;
	}
	return 1;
}

/* Returns the number of bytes written or -1 on error */
int64_t write_sectors(void* hDrive, uint64_t SectorSize, uint64_t StartSector, uint64_t nSectors, const void* pBuf)
{
	if (nSectors * SectorSize > 0xFFFFFFFFUL) {
		uprintf("write_sectors: nSectors x SectorSize is too big");
		return -1;
	}
	if (!full_pwrite(fd_of(hDrive), pBuf, (size_t)(nSectors * SectorSize), StartSector * SectorSize)) {
		uprintf("write_sectors: Write error at sector 0x%08" PRIx64 ": %s", StartSector, strerror(errno));
		return -1;
	}
	return (int64_t)(nSectors * SectorSize);
}

/* Returns the number of bytes read or -1 on error */
int64_t read_sectors(void* hDrive, uint64_t SectorSize, uint64_t StartSector, uint64_t nSectors, void* pBuf)
{
	if (nSectors * SectorSize > 0xFFFFFFFFUL) {
		uprintf("read_sectors: nSectors x SectorSize is too big");
		return -1;
	}
	if (!full_pread(fd_of(hDrive), pBuf, (size_t)(nSectors * SectorSize), StartSector * SectorSize)) {
		uprintf("read_sectors: Read error at sector 0x%08" PRIx64 ": %s", StartSector, strerror(errno));
		return -1;
	}
	return (int64_t)(nSectors * SectorSize);
}

int contains_data(FILE* fp, uint64_t Position, const void* pData, uint64_t Len)
{
	int r = 0;
	unsigned char* aucBuf = malloc(MAX_DATA_LEN);

	if (aucBuf == NULL)
		return 0;
	if (Len <= MAX_DATA_LEN && read_data(fp, Position, aucBuf, Len) && memcmp(pData, aucBuf, (size_t)Len) == 0)
		r = 1;
	free(aucBuf);
	return r;
}

/* Sector aligned read-modify-write, compatible with the existing ms-sys calls */
int read_data(FILE* fp, uint64_t Position, void* pData, uint64_t Len)
{
	FAKE_FD* fd = (FAKE_FD*)fp;
	uint64_t StartSector, EndSector, NumSectors;
	unsigned char* aucBuf;
	int r = 0;

	Position += fd->_offset;
	StartSector = Position / ulBytesPerSector;
	EndSector = (Position + Len + ulBytesPerSector - 1) / ulBytesPerSector;
	NumSectors = EndSector - StartSector;
	if (NumSectors * ulBytesPerSector > MAX_DATA_LEN) {
		uprintf("read_data: Please increase MAX_DATA_LEN in file.h");
		return 0;
	}
	aucBuf = malloc(MAX_DATA_LEN);
	if (aucBuf == NULL)
		return 0;
	if (read_sectors(fd->_handle, ulBytesPerSector, StartSector, NumSectors, aucBuf) > 0) {
		memcpy(pData, &aucBuf[Position - StartSector * ulBytesPerSector], (size_t)Len);
		r = 1;
	}
	free(aucBuf);
	return r;
}

int write_data(FILE* fp, uint64_t Position, const void* pData, uint64_t Len)
{
	FAKE_FD* fd = (FAKE_FD*)fp;
	uint64_t StartSector, EndSector, NumSectors;
	unsigned char* aucBuf;
	int r = 0;

	Position += fd->_offset;
	StartSector = Position / ulBytesPerSector;
	EndSector = (Position + Len + ulBytesPerSector - 1) / ulBytesPerSector;
	NumSectors = EndSector - StartSector;
	if (NumSectors * ulBytesPerSector > MAX_DATA_LEN) {
		uprintf("write_data: Please increase MAX_DATA_LEN in file.h");
		return 0;
	}
	aucBuf = malloc(MAX_DATA_LEN);
	if (aucBuf == NULL)
		return 0;
	if (read_sectors(fd->_handle, ulBytesPerSector, StartSector, NumSectors, aucBuf) > 0) {
		memcpy(&aucBuf[Position - StartSector * ulBytesPerSector], pData, (size_t)Len);
		if (write_sectors(fd->_handle, ulBytesPerSector, StartSector, NumSectors, aucBuf) > 0)
			r = 1;
	}
	free(aucBuf);
	return r;
}
