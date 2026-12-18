/* Arenas (DESIGN.md section 4): memory is taken in blocks and given back all at once. The core never calls malloc:
 * whoever makes an arena says where its blocks come from. */
#ifndef HELPER_ARENA_H
#define HELPER_ARENA_H

#include <stddef.h>

#include "text.h"

typedef void *(*arena_grow_fn)(void *ctx, size_t size);   /* a block aligned for any type, or NULL */
typedef void (*arena_release_fn)(void *ctx, void *block);

typedef struct arena_block arena_block;

typedef struct {
    arena_grow_fn grow;
    arena_release_fn release;
    void *ctx;
    size_t block_size;
    arena_block *head;
} arena;

void arena_init(arena *a, arena_grow_fn grow, arena_release_fn release, void *ctx, size_t block_size);

/* Memory for `size` bytes, aligned for any type and not cleared; NULL when no more can be had. */
void *arena_alloc(arena *a, size_t size);

/* A copy of `s` in the arena; the empty text for an empty `s`, and {NULL, 1} when no memory can be had. */
str arena_copy(arena *a, str s);

/* The bytes the arena holds now, in all its blocks. */
size_t arena_size(const arena *a);

/* Gives every block back. */
void arena_reset(arena *a);

#endif
