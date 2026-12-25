/* SPDX-License-Identifier: GPL-3.0-only */
/* Minimal freestanding stdlib for libkrypton: the module supplies these in
 * kr1_alloc.c. No libc is linked. */
#ifndef KR1_STDLIB_H
#define KR1_STDLIB_H

#include <stddef.h>

void *malloc(size_t n);
void *calloc(size_t n, size_t size);
void free(void *p);

#endif /* KR1_STDLIB_H */
