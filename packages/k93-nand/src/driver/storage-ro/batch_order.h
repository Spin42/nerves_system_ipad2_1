/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef K93_BATCH_ORDER_H
#define K93_BATCH_ORDER_H
#include "write_cache.h"

#define K93_BATCH_INDEXES 8

/* At low spare capacity the collector needs room to relocate a live victim
 * on its next pass. When live collection is deferred the next rollover can
 * consume a spare and still leave two. Slot 1023 is always the footer. */
static inline unsigned data_batch_slots(unsigned first_slot, u32 spares, int defer_live)
{
    unsigned slots = first_slot < 1023 ? 1023 - first_slot : 0;
    if (defer_live && spares > 2)
        return slots;
    return slots > 1 ? slots / 2 : slots;
}

/* Select a contiguous input prefix that fits one checkpoint, then put its
 * pages in mapping-window order. The first page stays first. A caller must
 * publish the entire plan or return an error before acknowledging the prefix. */
static unsigned plan_index_groups(const u32 *lpns, unsigned count, unsigned capacity, u8 *order)
{
    u32 windows[K93_BATCH_INDEXES];
    u8 group_of[K93_CACHE_PAGES];
    unsigned groups = 0, used, out = 0, group, page;
    for (used = 0; used < count; ++used) {
        u32 window = lpns[used] / 2048;
        for (group = 0; group < groups && windows[group] != window; ++group)
            ;
        if (group == groups) {
            if (groups == capacity)
                break;
            windows[groups++] = window;
        }
        group_of[used] = group;
    }
    for (group = 0; group < groups; ++group)
        for (page = 0; page < used; ++page)
            if (group_of[page] == group)
                order[out++] = page;
    return used;
}
#endif
