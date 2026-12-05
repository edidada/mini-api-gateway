/* gw_arena.h - request scoped bump allocator (memory pool, phase 7). */
#ifndef GW_ARENA_H
#define GW_ARENA_H

#include "gw_common.h"

typedef struct gw_arena_block {
    struct gw_arena_block *next;
    size_t size;
    size_t used;
    /* payload follows */
} gw_arena_block;

typedef struct gw_arena {
    gw_arena_block *head;
    size_t block_size;
    size_t total;
} gw_arena;

void gw_arena_init(gw_arena *a, size_t block_size);
void *gw_arena_alloc(gw_arena *a, size_t n);
char *gw_arena_strdup(gw_arena *a, const char *s);
void gw_arena_reset(gw_arena *a);
void gw_arena_destroy(gw_arena *a);

#endif /* GW_ARENA_H */
