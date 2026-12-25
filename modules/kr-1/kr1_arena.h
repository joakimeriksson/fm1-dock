/* SPDX-License-Identifier: GPL-3.0-only */
/* KR-1's module-local arena: libkrypton allocates its context and the shared
 * sine table through malloc/calloc. The arena is deliberately small (the dry
 * build needs about 16 KiB); reverb is not part of the first version. */
#ifndef KR1_ARENA_H
#define KR1_ARENA_H

#include <stddef.h>

#define KR1_ARENA_SIZE (24u * 1024u)

void kr1_arena_reset(void);
size_t kr1_arena_used(void);
size_t kr1_arena_size(void);

#endif /* KR1_ARENA_H */
