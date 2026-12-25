/* SPDX-License-Identifier: GPL-3.0-only */
/* The module's allocator. libkrypton calls malloc/calloc/free during
 * krypton_create_context(); the module links against no libc, so those names
 * resolve here.
 *
 * This is a small first-fit free-list over a fixed arena, not a general heap.
 * It must free the context from under the shared sine table: libkrypton
 * allocates the context first, then the once-only sine table, so a strict
 * last-in-first-out arena would leak the context on every init/release cycle. */
#include <stddef.h>
#include <stdint.h>

#include "kr1_arena.h"

typedef struct kr1_block {
    uint32_t size;                             /* payload bytes */
    uint32_t free;
} kr1_block_t;

static uint8_t arena[KR1_ARENA_SIZE] __attribute__((aligned(8)));
static kr1_block_t *head;
static size_t used_bytes;

static size_t aligned(size_t n)
{
    return (n + 7u) & ~(size_t)7u;
}

static void ensure_head(void)
{
    if (!head) {
        head = (kr1_block_t *)arena;
        head->size = (uint32_t)(sizeof(arena) - sizeof(kr1_block_t));
        head->free = 1u;
    }
}

static kr1_block_t *next_block(const kr1_block_t *b)
{
    return (kr1_block_t *)((uint8_t *)(b + 1) + b->size);
}

void kr1_arena_reset(void)
{
    /* The host clears the module's .bss before init(), so libkrypton's
     * once-only sine table and every other static start fresh. Drop the
     * previous session's blocks with it. */
    head = 0;
    used_bytes = 0;
}

size_t kr1_arena_used(void)
{
    return used_bytes;
}

size_t kr1_arena_size(void)
{
    return sizeof(arena);
}

void *malloc(size_t n)
{
    kr1_block_t *b;
    uint8_t *end = arena + sizeof(arena);
    size_t size;

    if (n == 0u)
        n = 1u;
    size = aligned(n);
    if (size < n || size > sizeof(arena) - sizeof(kr1_block_t))
        return 0;
    ensure_head();

    for (b = head; (uint8_t *)b + sizeof(*b) <= end; b = next_block(b)) {
        if (b->free && b->size >= size) {
            uint32_t remain = b->size - (uint32_t)size;
            if (remain >= sizeof(kr1_block_t) + 8u) {
                kr1_block_t *nxt = (kr1_block_t *)((uint8_t *)(b + 1) + size);
                nxt->size = remain - (uint32_t)sizeof(kr1_block_t);
                nxt->free = 1u;
                b->size = (uint32_t)size;
            }
            b->free = 0u;
            used_bytes += b->size;
            return (void *)(b + 1);
        }
    }
    return 0;
}

void *calloc(size_t n, size_t size)
{
    size_t total;
    uint8_t *p;
    size_t i;

    if (n != 0u && size > (size_t)-1 / n)
        return 0;
    total = n * size;
    p = (uint8_t *)malloc(total);
    if (!p)
        return 0;
    for (i = 0; i < total; i++)
        p[i] = 0u;
    return p;
}

void free(void *p)
{
    kr1_block_t *b;
    kr1_block_t *nxt;
    uint8_t *end = arena + sizeof(arena);

    if (p == 0 || head == 0)
        return;
    b = (kr1_block_t *)p - 1;
    if (b < head || (uint8_t *)b >= end || b->free)
        return;                                /* not one of ours, or a double free */
    b->free = 1u;
    used_bytes -= b->size;

    /* Coalesce forward. The arena is small enough that a single forward pass
     * keeps it usable without a previous-block link. */
    while ((uint8_t *)(nxt = next_block(b)) + sizeof(*nxt) <= end && nxt->free) {
        b->size += (uint32_t)sizeof(kr1_block_t) + nxt->size;
        b->free = 1u;
    }
}
