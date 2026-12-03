/*
 * isoLX: C interface to the bundled ms-sys and Syslinux code.
 * Copyright © 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <stdint.h>
#include <stdio.h>

#include "file.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Where uprintf() output goes (default: stderr) */
void isolx_bootrec_set_log(void (*fn)(const char*));
void uprintf(const char* format, ...) __attribute__((format(printf, 1, 2)));

/* Makes a FAKE_FD that ms-sys functions accept as a FILE*: all I/O is done with
   pread/pwrite on fildes, at offset + position */
void isolx_fake_fd_init(FAKE_FD* fd, int fildes, uint64_t offset);

#ifdef __cplusplus
}
#endif
