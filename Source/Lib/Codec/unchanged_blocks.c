/*
 * See unchanged_blocks.h
 */
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "unchanged_blocks.h"

void svt_aom_ub_free(UnchangedBlocksState* st) {
    if (!st) {
        return;
    }
    for (uint32_t i = 0; i < st->rec_cnt; i++) {
        free(st->rec[i].stale);
    }
    free(st->rec);
    free(st->runs);
    free(st->need[0]);
    free(st->need[1]);
    memset(st, 0, sizeof(*st));
}

bool svt_aom_ub_get_picture(const EbBufferHeaderType* hdr, uint32_t luma_width, uint32_t luma_height, UbPicture* pic) {
    memset(pic, 0, sizeof(*pic));
    // A caller built against a header without the field passes a smaller size
    if (hdr->size < offsetof(EbBufferHeaderType, unchanged_blocks_flags) + sizeof(hdr->unchanged_blocks_flags) ||
        !hdr->unchanged_blocks || !luma_width || !luma_height) {
        return false;
    }
    pic->map          = hdr->unchanged_blocks;
    pic->blocks_w     = (luma_width + UB_BLOCK_SIZE - 1) / UB_BLOCK_SIZE;
    pic->blocks_h     = (luma_height + UB_BLOCK_SIZE - 1) / UB_BLOCK_SIZE;
    pic->allow_repeat = (hdr->unchanged_blocks_flags & EB_UNCHANGED_BLOCKS_ALLOW_REPEAT_CODING) != 0;
    return true;
}

static UbBufferRecord* find_record(UnchangedBlocksState* st, const void* key, bool create) {
    for (uint32_t i = 0; i < st->rec_cnt; i++) {
        if (st->rec[i].key == key) {
            return &st->rec[i];
        }
    }
    if (!create) {
        return NULL;
    }
    if (st->rec_cnt == st->rec_cap) {
        const uint32_t  cap = st->rec_cap ? st->rec_cap * 2 : 16;
        UbBufferRecord* n   = (UbBufferRecord*)realloc(st->rec, cap * sizeof(*n));
        if (!n) {
            return NULL;
        }
        st->rec     = n;
        st->rec_cap = cap;
    }
    UbBufferRecord* r = &st->rec[st->rec_cnt++];
    memset(r, 0, sizeof(*r));
    r->key = key;
    return r;
}

void svt_aom_ub_invalidate(UnchangedBlocksState* st, const void* key) {
    UbBufferRecord* r = find_record(st, key, false);
    if (r) {
        r->valid = false;
    }
}

void svt_aom_ub_plan_copy(UnchangedBlocksState* st, const UbPicture* pic, const void* key[2],
                          const uint8_t* mask_out[2]) {
    mask_out[0] = mask_out[1] = NULL;
    if (!pic->map) {
        return;
    }
    const uint32_t n = pic->blocks_w * pic->blocks_h;
    for (int p = 0; p < 2; p++) {
        UbBufferRecord* r = find_record(st, key[p], true);
        if (!r || !r->valid || r->blocks_w != pic->blocks_w || r->blocks_h != pic->blocks_h) {
            continue; // whole copy
        }
        if (st->need_cap < n) {
            for (int q = 0; q < 2; q++) {
                free(st->need[q]);
                st->need[q] = NULL;
            }
            st->need_cap = 0;
            st->need[0]  = (uint8_t*)malloc(n);
            st->need[1]  = (uint8_t*)malloc(n);
            if (!st->need[0] || !st->need[1]) {
                free(st->need[0]);
                free(st->need[1]);
                st->need[0] = st->need[1] = NULL;
                return;
            }
            st->need_cap = n;
        }
        // Copy the blocks the caller marks changed, and those that changed since this buffer was written
        for (uint32_t i = 0; i < n; i++) {
            st->need[p][i] = (uint8_t)(!pic->map[i] || r->stale[i]);
        }
        mask_out[p] = st->need[p];
    }
}

void svt_aom_ub_commit(UnchangedBlocksState* st, const UbPicture* pic, const void* key[2], bool dropped) {
    const uint32_t n = pic->map ? pic->blocks_w * pic->blocks_h : 0;

    // 1. Pooled buffers: the two just written now hold the picture; every other one differs where it changed.
    for (uint32_t i = 0; i < st->rec_cnt; i++) {
        UbBufferRecord* r = &st->rec[i];
        if (r->key == key[0] || r->key == key[1]) {
            continue;
        }
        if (!pic->map || (r->valid && (r->blocks_w != pic->blocks_w || r->blocks_h != pic->blocks_h))) {
            r->valid = false;
            continue;
        }
        if (r->valid) {
            for (uint32_t b = 0; b < n; b++) {
                r->stale[b] |= (uint8_t)!pic->map[b];
            }
        }
    }
    for (int p = 0; p < 2; p++) {
        UbBufferRecord* r = find_record(st, key[p], true);
        if (!r) {
            continue;
        }
        if (!pic->map) {
            r->valid = false; // content is the picture, but no block grid to describe it by
            continue;
        }
        if (r->stale_cap < n) {
            uint8_t* s = (uint8_t*)realloc(r->stale, n);
            if (!s) {
                r->valid = false;
                continue;
            }
            r->stale     = s;
            r->stale_cap = n;
        }
        memset(r->stale, 0, n);
        r->blocks_w = pic->blocks_w;
        r->blocks_h = pic->blocks_h;
        r->valid    = true;
    }

    // 2. Run lengths. A picture without a map, a first picture, a change of grid, and a picture whose
    //    predecessor was dropped (so is not what the encoder predicts from) all start from zero.
    const bool continues = pic->map && st->runs && st->blocks_w == pic->blocks_w && st->blocks_h == pic->blocks_h &&
        !st->prev_skipped;
    if (pic->map && st->runs_cap < n) {
        uint8_t* r = (uint8_t*)realloc(st->runs, n);
        if (r) {
            st->runs     = r;
            st->runs_cap = n;
        }
    }
    if (st->runs_cap >= n && n) {
        for (uint32_t b = 0; b < n; b++) {
            st->runs[b] = (continues && pic->map[b]) ? (uint8_t)(st->runs[b] < 255 ? st->runs[b] + 1 : 255) : 0;
        }
        st->blocks_w = pic->blocks_w;
        st->blocks_h = pic->blocks_h;
    } else {
        // no map (or no memory): forget all runs
        st->blocks_w = st->blocks_h = 0;
        if (st->runs_cap) {
            memset(st->runs, 0, st->runs_cap);
        }
    }
    st->prev_skipped = dropped;
}

bool svt_aom_ub_copy_runs(const UnchangedBlocksState* st, const UbPicture* pic, uint8_t* dst, uint32_t dst_cap) {
    const uint32_t n = pic->blocks_w * pic->blocks_h;
    if (!pic->map || !st->runs || st->blocks_w != pic->blocks_w || st->blocks_h != pic->blocks_h || n > dst_cap) {
        return false;
    }
    memcpy(dst, st->runs, n);
    return true;
}
