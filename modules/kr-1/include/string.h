/* SPDX-License-Identifier: GPL-3.0-only */
/* Minimal freestanding string.h; the implementations are modules/lib/hb_lib.c. */
#ifndef KR1_STRING_H
#define KR1_STRING_H

#include <stddef.h>

void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
size_t strlen(const char *s);

#endif /* KR1_STRING_H */
