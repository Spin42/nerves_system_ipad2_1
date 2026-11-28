/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_BLANK_WITNESS_H
#define K93_BLANK_WITNESS_H

/* A checked page may be consumed once in the current transaction. Group the
 * 256 physical pages in a lane so a long contiguous append occupies one
 * slot per bank. Replacement can only cause an additional physical read. */
#define K93_WITNESS_BLOCKS_PER_BANK 8
struct blank_lane {
    u32 key;
    u32 pages[8];
};
struct blank_witness {
    struct blank_lane slots[4][K93_WITNESS_BLOCKS_PER_BANK];
    bool active;
};

static inline u32 lane_key(const struct nw_location *loc)
{
    return 1 + loc->bank * 2048 + loc->block;
}

static inline struct blank_lane *transaction_lane(struct blank_witness *witness,
                                                   const struct nw_location *loc)
{
    struct blank_lane *slots;
    unsigned i;
    if (!witness->active || loc->bank >= 4 || loc->block >= 2048 || loc->page >= 256)
        return NULL;
    slots = witness->slots[loc->bank];
    for (i = 0; i < K93_WITNESS_BLOCKS_PER_BANK; ++i)
        if (!slots[i].key || slots[i].key == lane_key(loc))
            return &slots[i];
    return &slots[loc->block % K93_WITNESS_BLOCKS_PER_BANK];
}

static inline void remember_blank(struct blank_witness *witness, const struct nw_location *loc)
{
    struct blank_lane *lane = transaction_lane(witness, loc);
    if (!lane)
        return;
    if (lane->key != lane_key(loc)) {
        memset(lane->pages, 0, sizeof(lane->pages));
        lane->key = lane_key(loc);
    }
    lane->pages[loc->page / 32] |= 1u << (loc->page % 32);
}

static inline bool take_blank(struct blank_witness *witness, const struct nw_location *loc)
{
    struct blank_lane *lane = transaction_lane(witness, loc);
    u32 bit;
    if (!lane || lane->key != lane_key(loc))
        return false;
    bit = 1u << (loc->page % 32);
    if (!(lane->pages[loc->page / 32] & bit))
        return false;
    lane->pages[loc->page / 32] &= ~bit;
    return true;
}
/* A qualified four-lane block is read back in full as blank before
 * any lane is recorded here. Each physical program consumes its own page before DMA.
 * Tracking a bounded set of recently erased lanes avoids a device-wide map. */
static struct blank_lane erased_lanes[64];

static inline struct blank_lane *lane_slot(const struct nw_location *loc)
{
    return &erased_lanes[(loc->block * 7 + loc->bank) % 64];
}

static inline void remember_erased_lane(const struct nw_location *loc)
{
    struct blank_lane *lane = lane_slot(loc);
    lane->key = lane_key(loc);
    memset(lane->pages, 0xff, sizeof(lane->pages));
}

static inline bool lane_has_blank_page(const struct nw_location *loc)
{
    struct blank_lane *lane = lane_slot(loc);
    return lane->key == lane_key(loc) && (lane->pages[loc->page / 32] & (1u << (loc->page % 32)));
}

static inline void forget_program_page(const struct nw_location *loc)
{
    struct blank_lane *lane = lane_slot(loc);
    if (lane->key == lane_key(loc))
        lane->pages[loc->page / 32] &= ~(1u << (loc->page % 32));
}

static inline bool entire_lane_blank(const struct nw_location *loc)
{
    struct blank_lane *lane = lane_slot(loc);
    unsigned i;
    if (lane->key != lane_key(loc))
        return false;
    for (i = 0; i < 8; ++i)
        if (lane->pages[i] != U32_MAX)
            return false;
    return true;
}
#endif
