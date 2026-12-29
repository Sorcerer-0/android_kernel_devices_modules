/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _X6837_STRING_COMPAT_H
#define _X6837_STRING_COMPAT_H
#ifdef __KERNEL__
#include <linux/string.h>
#include <linux/version.h>
#else
#include <string.h>
#endif

/*
 * Linux 7.3 removed strncpy(). Vendor protocols still use fixed-width,
 * zero-padded fields. Preserve that behavior, including a full-width
 * nonterminated result, while using the kernel's bounded primitives.
 */
static inline char *x6837_strncpy(char *dest, const char *src, size_t count)
{
	size_t length = strnlen(src, count);

	memcpy(dest, src, length);
	if (length < count)
		memset(dest + length, 0, count - length);
	return dest;
}

#ifdef __KERNEL__
#if LINUX_VERSION_CODE >= KERNEL_VERSION(7, 3, 0)
#define strncpy x6837_strncpy
#endif
#endif
#endif
