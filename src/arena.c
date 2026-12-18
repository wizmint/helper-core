#include "arena.h"

#include <stdint.h>

struct arena_block {
    arena_block *next;
    size_t cap;
    size_t used;
};

static size_t align_up(size_t n, size_t to)
{
    return (n + to - 1) & ~(to - 1);
}

static size_t header_size(void)
{
    return align_up(sizeof(arena_block), _Alignof(max_align_t));
}

void arena_init(arena *a, arena_grow_fn grow, arena_release_fn release, void *ctx, size_t block_size)
{
    a->grow = grow;
    a->release = release;
    a->ctx = ctx;
    a->block_size = block_size;
    a->head = NULL;
}

void *arena_alloc(arena *a, size_t size)
{
    const size_t align = _Alignof(max_align_t);
    if (size == 0)
        size = 1;
    if (size > SIZE_MAX - align - header_size())
        return NULL;
    size = align_up(size, align);
    arena_block *b = a->head;
    if (b == NULL || b->cap - b->used < size) {
        size_t cap = size > a->block_size ? size : a->block_size;
        b = a->grow(a->ctx, header_size() + cap);
        if (b == NULL)
            return NULL;
        b->next = a->head;
        b->cap = cap;
        b->used = 0;
        a->head = b;
    }
    void *p = (unsigned char *)b + header_size() + b->used;
    b->used += size;
    return p;
}

str arena_copy(arena *a, str s)
{
    if (s.n == 0)
        return (str){ "", 0 };
    char *p = arena_alloc(a, s.n);
    if (p == NULL)
        return (str){ NULL, 1 };
    memcpy(p, s.p, s.n);
    return (str){ p, s.n };
}

size_t arena_size(const arena *a)
{
    size_t total = 0;
    for (const arena_block *b = a->head; b != NULL; b = b->next)
        total += header_size() + b->cap;
    return total;
}

void arena_reset(arena *a)
{
    arena_block *b = a->head;
    while (b != NULL) {
        arena_block *next = b->next;
        a->release(a->ctx, b);
        b = next;
    }
    a->head = NULL;
}
