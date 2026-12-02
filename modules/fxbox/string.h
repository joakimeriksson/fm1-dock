/* SPDX-License-Identifier: GPL-3.0-only */
/* Freestanding: what md/ takes from <string.h> (modules/lib/hb_lib.c has them; orrery-fm1 module/string.h) */
#ifndef FXBOX_STRING_H
#define FXBOX_STRING_H
#include <stddef.h>
void *memset(void *, int, size_t);
void *memcpy(void *, const void *, size_t);
int memcmp(const void *, const void *, size_t);
#endif
