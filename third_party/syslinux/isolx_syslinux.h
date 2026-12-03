/*
 * isoLX: C interface to the bundled Syslinux installer code.
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#include "libfat/libfat.h"
#include "libinstaller/setadv.h"
#include "libinstaller/syslxfs.h"

typedef uint64_t sector_t;

/* A file system at byte offset 'offset' of 'fd' */
struct isolx_volume {
	int fd;
	uint64_t offset;
};

extern uint8_t* syslinux_ldlinux_buf[2];
extern uint32_t syslinux_ldlinux_len[2];

void isolx_syslinux_set_sector_size(uint32_t size);
/* libfat read callback: pp is a struct isolx_volume* */
int isolx_libfat_readfile(intptr_t pp, void* buf, size_t secsize, libfat_sector_t sector);

void syslinux_make_bootsect(void* bs, int fs_type);
const char* syslinux_check_bootsect(const void* bs, int* fs_type);
int syslinux_patch(const sector_t* sectors, int nsectors, int stupid, int raid_mode,
	const char* subdir, const char* subvol);

#ifdef __cplusplus
}
#endif
