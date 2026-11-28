/* SPDX-License-Identifier: GPL-2.0-only */
#include "read_bus_order.h"
#define K93_MAP_BATCH 16
/* Scratch belongs to the map scan under the volume mutex. It is filled
 * afresh from NAND for every scan, including both sides of an erase. */
static u8 scan_rows[K93_MAP_BATCH][K93_CHECKPOINT_RECORD_BYTES];
static struct pending_read scan_reads[K93_MAP_BATCH], scan_order[K93_MAP_BATCH];

static int prefetch_map_windows(u32 start, u32 end, u32 excluded,
                                const struct staged_index_span *span, const u16 *repair)
{
    u8 slots[2][K93_MAP_BATCH], order[K93_MAP_BATCH];
    unsigned counts[2] = {}, window, bus, i, paired;
    for (window = start; window < end && window - start < K93_MAP_BATCH; ++window) {
        unsigned i = window - start;
        u32 token = context_word(directory + 4 * window);
        struct pending_read *read = &scan_reads[i];
        if (token == U32_MAX)
            continue;
        if (token / 1024 == excluded)
            return -EIO;
        if ((span && token / 1024 == span->victim) || (repair && repair[window] != (u16)~0U))
            continue;
        if (resolve_scan_page(token, read))
            return -EIO;
        read->main = scan_rows[i];
        read->meta = scan_rows[i] + 8192;
        bus = read->loc.bank % 2;
        slots[bus][counts[bus]++] = i;
    }

    /* Interleave physical reads even when nearby logical windows cluster on
     * the same bus. The destination pointers preserve logical hash order. */
    paired = order_read_slots(slots[0], counts[0], slots[1], counts[1], order);
    if (paired) {
        for (i = 0; i < paired; ++i)
            scan_order[i] = scan_reads[order[i]];
        if (read_physical_run(scan_order, paired, K93_STORAGE_READ_DATA))
            return -EIO;
        paired_gc_map_pages += paired;
    }
    for (i = paired; i < counts[0] + counts[1]; ++i) {
        unsigned slot = order[i];
        u32 token = context_word(directory + 4 * (start + slot));
        if (read_token(token, scan_rows[slot], scan_rows[slot] + 8192))
            return -EIO;
    }
    return 0;
}
