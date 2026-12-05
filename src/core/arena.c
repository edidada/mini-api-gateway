/* arena.c - bump allocator backing per-request metadata. */

#include "gw_arena.h"

#define GW_ARENA_ALIGN 16

void gw_arena_init(gw_arena *a, size_t block_size)
{
    a->head = NULL;
    a->block_size = block_size < 1024 ? 1024 : block_size;
    a->total = 0;
}

void *gw_arena_alloc(gw_arena *a, size_t n)
{
    size_t need;
    size_t pad;
    gw_arena_block *blk;
    char *base;

    if (n == 0) {
        n = 1;
    }
    need = (n + (GW_ARENA_ALIGN - 1)) & ~(size_t)(GW_ARENA_ALIGN - 1);
    blk = a->head;
    base = blk != NULL ? (char *)(blk + 1) : NULL;
    /* The block header is not a multiple of GW_ARENA_ALIGN, so each payload is
     * realigned relative to the malloc()ed address. */
    pad = base != NULL ? ((GW_ARENA_ALIGN - ((uintptr_t)base & (GW_ARENA_ALIGN - 1))) &
                          (GW_ARENA_ALIGN - 1))
                       : 0;
    if (blk != NULL && blk->size - blk->used >= need + pad) {
        void *p = base + blk->used + pad;
        blk->used += need + pad;
        a->total += need + pad;
        return p;
    }
    {
        size_t size = a->block_size;
        if (size < need) {
            size = need;
        }
        blk = (gw_arena_block *)malloc(sizeof(gw_arena_block) + size + GW_ARENA_ALIGN);
        if (blk == NULL) {
            return NULL;
        }
        base = (char *)(blk + 1);
        pad = (GW_ARENA_ALIGN - ((uintptr_t)base & (GW_ARENA_ALIGN - 1))) & (GW_ARENA_ALIGN - 1);
        blk->size = size;
        blk->used = pad + need;
        blk->next = a->head;
        a->head = blk;
        a->total += need + pad + sizeof(gw_arena_block);
        return base + pad;
    }
}

char *gw_arena_strdup(gw_arena *a, const char *s)
{
    size_t len;
    char *p;

    if (s == NULL) {
        return NULL;
    }
    len = strlen(s);
    p = (char *)gw_arena_alloc(a, len + 1);
    if (p == NULL) {
        return NULL;
    }
    memcpy(p, s, len + 1);
    return p;
}

void gw_arena_reset(gw_arena *a)
{
    gw_arena_block *blk = a->head;

    while (blk != NULL) {
        gw_arena_block *next = blk->next;
        free(blk);
        blk = next;
    }
    a->head = NULL;
    a->total = 0;
}

void gw_arena_destroy(gw_arena *a)
{
    gw_arena_reset(a);
}
