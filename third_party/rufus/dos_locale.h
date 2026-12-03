/*
 * isoLX: FreeDOS keyboard and codepage tables from Rufus's dos_locale.c
 * Copyright © 2011-2026 Pete Batard, 2026 isoLX contributors
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Index of the FreeDOS KEYBOARD.SYS file that has keyboard 'kb', or -1 */
int isolx_dos_kbdrv(const char* kb);
const char* isolx_dos_kbdrv_name(int kbdrv);
unsigned long isolx_dos_kbdrv_default_cp(int kbdrv);
/* Human readable names, NULL if unknown */
const char* isolx_dos_kb_name(const char* kb);
const char* isolx_dos_cp_name(unsigned long cp);
/* EGA codepage file for cp, NULL if none */
const char* isolx_dos_ega(unsigned long cp);
unsigned long isolx_dos_upgrade_cp(unsigned long cp);

#ifdef __cplusplus
}
#endif
