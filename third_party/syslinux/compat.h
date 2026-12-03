/*
 * isoLX: Linux replacements for the Windows helpers used by Rufus's copy of
 * Syslinux (modified for isoLX).
 */
#pragma once
#include <stdlib.h>

static inline void* _mm_malloc(size_t size, size_t align)
{
	void* p = NULL;
	if (posix_memalign(&p, align < sizeof(void*) ? sizeof(void*) : align, size) != 0)
		return NULL;
	return p;
}
#define _mm_free(p) free(p)
