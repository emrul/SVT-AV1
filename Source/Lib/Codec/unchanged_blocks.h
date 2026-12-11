/*
 * Per-picture "unchanged blocks" hint (EbBufferHeaderType::unchanged_blocks).
 *
 * The caller may tell the encoder which 16x16 blocks of an input picture are identical to the previous input
 * picture. This module keeps the bookkeeping that makes that hint usable:
 *   - which blocks of each pooled input buffer still differ from the latest picture, so the input copy can be
 *     limited to the blocks that changed;
 *   - for each block, in how many consecutive pictures it has been marked unchanged, so the encoder can tell
 *     whether "unchanged" reaches back as far as the reference picture a block is predicted from.
 *
 * Everything here runs on the thread that calls svt_av1_enc_send_picture().
 */
#ifndef UNCHANGED_BLOCKS_H
#define UNCHANGED_BLOCKS_H

#include <stdbool.h>
#include <stdint.h>
#include "EbSvtAv1.h"

#define UB_BLOCK_SIZE 16

typedef struct UbBufferRecord {
    const void* key; // pooled input buffer header this record describes
    uint32_t    blocks_w, blocks_h; // block grid the record was last valid for
    uint8_t*    stale; // 1 = block may differ from the latest picture sent
    uint32_t    stale_cap;
    bool        valid; // false: nothing is known, copy the buffer whole
} UbBufferRecord;

typedef struct UnchangedBlocksState {
    UbBufferRecord* rec;
    uint32_t        rec_cnt, rec_cap;
    // Run lengths of the latest picture: consecutive pictures, ending with it, each marked unchanged
    uint8_t* runs;
    uint32_t runs_cap;
    uint32_t blocks_w, blocks_h;
    bool     prev_skipped; // the previous picture was dropped before encoding
    // Blocks to copy into the buffer being filled: luma and chroma are separate pooled buffers
    uint8_t* need[2];
    uint32_t need_cap;
} UnchangedBlocksState;

typedef struct UbPicture {
    const uint8_t* map; // caller's map, NULL if the picture is to be handled without one
    uint32_t       blocks_w, blocks_h;
    uint32_t       width, height; // luma size of the picture the map describes
    bool           allow_repeat;
} UbPicture;

void svt_aom_ub_free(UnchangedBlocksState* st);

// Reads the hint from the caller's header; returns false (pic->map == NULL) when absent, when the caller's
// header is too small to carry it, or when the picture geometry does not allow it.
bool svt_aom_ub_get_picture(const EbBufferHeaderType* hdr, uint32_t luma_width, uint32_t luma_height, UbPicture* pic);

// Forget what is known about a pooled buffer (resized or newly allocated).
void svt_aom_ub_invalidate(UnchangedBlocksState* st, const void* key);

// Work out which blocks of the luma buffer `key[0]` and of the chroma buffer `key[1]` must be copied. Returns
// per plane type (0 luma, 1 chroma) a per-block mask, or NULL where the whole plane is to be copied.
// Out of memory degrades to whole copies.
void svt_aom_ub_plan_copy(UnchangedBlocksState* st, const UbPicture* pic, const void* key[2],
                          const uint8_t* mask_out[2]);

// The picture has been copied (whole, or by `mask`): record it in the pooled buffers' records, update run lengths.
// `pic->map == NULL` marks every other buffer unknown and ends every run.
void svt_aom_ub_commit(UnchangedBlocksState* st, const UbPicture* pic, const void* key[2], bool dropped);

// Copy the run lengths of the latest picture (valid after commit with a map) to `dst`.
bool svt_aom_ub_copy_runs(const UnchangedBlocksState* st, const UbPicture* pic, uint8_t* dst, uint32_t dst_cap);

// Whether the part inside the picture of the width x height luma area at (org_x, org_y) can be coded as a repeat
// of its first list-0 reference: the caller allowed it, and every 16x16 block the area touches has been marked
// unchanged in every picture since that reference (a block's run length reaches back at least as far as the
// reference is). Never true for a base-layer picture (see enc_dec_process.c, sb_repeats_reference()). Motion
// estimation asks it of the (picture-clipped) block it works on; edge superblocks qualify.
struct PictureParentControlSet;
bool svt_aom_area_repeats_reference(const struct PictureParentControlSet* ppcs, uint32_t org_x, uint32_t org_y,
                                    uint32_t width, uint32_t height);

// Whether the 64x64 superblock at (org_x, org_y) lies wholly inside the picture the hint describes. The format has
// no 64x64 block for a superblock the edge cuts, so only a complete one can be coded as a single repeat block.
bool svt_aom_b64_is_complete(const struct PictureParentControlSet* ppcs, uint32_t org_x, uint32_t org_y);

#endif
