/*
 * isoLX: globals and I/O callbacks that Rufus's syslinux.c provided to the
 * bundled libfat and libinstaller (modified for isoLX: fd based I/O).
 * Copyright 2012-2024 Pete Batard, 2026 isoLX contributors
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */
#define _GNU_SOURCE
#include <errno.h>
#include <stdint.h>
#include <unistd.h>

#include "libfat/libfat.h"
#include "libinstaller/syslinux.h"
#include "isolx_syslinux.h"

uint8_t* syslinux_ldlinux_buf[2] = { NULL, NULL };
uint32_t syslinux_ldlinux_len[2] = { 0, 0 };

/* Workaround for 4K support */
uint32_t SECTOR_SHIFT = 9;
uint32_t SECTOR_SIZE = 512;
uint32_t LIBFAT_SECTOR_SHIFT = 9;
uint32_t LIBFAT_SECTOR_SIZE = 512;
uint32_t LIBFAT_SECTOR_MASK = 511;

void isolx_syslinux_set_sector_size(uint32_t size)
{
	uint32_t s = size, shift = 0;
	while (s >>= 1)
		shift++;
	SECTOR_SHIFT = LIBFAT_SECTOR_SHIFT = shift;
	SECTOR_SIZE = LIBFAT_SECTOR_SIZE = size;
	LIBFAT_SECTOR_MASK = size - 1;
}

int isolx_libfat_readfile(intptr_t pp, void* buf, size_t secsize, libfat_sector_t sector)
{
	const struct isolx_volume* v = (const struct isolx_volume*)pp;
	uint8_t* p = buf;
	size_t left = secsize;
	off_t off = (off_t)(v->offset + (uint64_t)sector * secsize);

	while (left > 0) {
		ssize_t r = pread(v->fd, p, left, off);
		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return 0;
		p += r;
		left -= (size_t)r;
		off += r;
	}
	return (int)secsize;
}
