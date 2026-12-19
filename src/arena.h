#ifndef HELPER_ARENA_H
#define HELPER_ARENA_H

#include <stddef.h>

#include "text.h"

typedef void *(*arena_grow_fn)(void *ctx, size_t size);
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

void *arena_alloc(arena *a, size_t size);

str arena_copy(arena *a, str s);

size_t arena_size(const arena *a);

void arena_reset(arena *a);

#endif
