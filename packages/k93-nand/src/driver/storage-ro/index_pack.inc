/* SPDX-License-Identifier: GPL-2.0-only */
#include "../k93_data_gc.h"

/* A normal low-spare append uses at most half the remaining data tail
 * (one page when only one slot remains). Keep enough space for the
 * selected data victim even if each live page needs a separate index.
 * Ordinary appends can only remove references from a closed data block. */
static bool data_gc_can_yield(const u16 controls[3], u32 index_cursor, u32 reserved_indexes)
{
    u32 spares = context_word(context_capture + 36);
    u32 data_cursor = get_unaligned_le16(context_capture + 0x6e);
    u32 victim, live;

    if (spares > 2)
        return true;
    if (spares != 2 || !READ_ONCE(defer_data_gc) || data_cursor >= 1023 ||
        index_cursor > 1023 || reserved_indexes > 1023 - index_cursor ||
        k93_data_gc_select(context_capture, sizeof(context_capture), controls, &victim, &live))
        return false;
    return live <= 1023 - index_cursor - reserved_indexes && 1023 - data_cursor > 2 * live;
}

/* Consolidating two half-full blocks once leaves an extra spare. Later
 * rollovers can collect the short-lived indexes instead of copying half
 * the directory again. Use exactly the ordinary move and release protocol. */
static int maintain_indexes(const u16 controls[3], unsigned *foreground_indexes)
{
    u32 spares = context_word(context_capture + 40);
    u32 block = context_word(context_capture + 24);
    u32 used = context_word(context_capture + 48);
    u32 cursor = get_unaligned_le16(context_capture + 0x70);
    u32 active, victim, live;
    int rc;
    *foreground_indexes = K93_BATCH_INDEXES;
    if (index_audit.phase != AUDIT_IDLE) {
        /* Finish synchronously if an ordinary eight-window append could
         * exhaust the tail or a data relocation may need the remaining space. */
        do {
            rc = index_release_step(index_audit.victim, controls);
            if (rc)
                return rc;
        } while (index_audit.phase != AUDIT_IDLE &&
                 (spares < 1 || cursor > 1023 - K93_BATCH_INDEXES ||
                  !data_gc_can_yield(controls, cursor, K93_BATCH_INDEXES)));
        return 0;
    }
    if (spares < 2) {
        if (spares == 1 && slice_index_gc && cursor < 1023 &&
            !k93_gc_select(context_capture, sizeof(context_capture), controls, &victim, &live) && live <= 1023 - cursor) {
            if (!live) {
                if (cache_erase_refs && cursor <= 1023 - K93_BATCH_INDEXES &&
                    data_gc_can_yield(controls, cursor, K93_BATCH_INDEXES))
                    return index_release_step(victim, controls);
                return reclaim_index(controls);
            }
            u32 n = live < 16 ? live : 16;
            /* The encoder can split a foreground batch at a window
             * boundary. Share the remaining append slots across all move
             * steps, leaving at least one foreground window after each. */
            u32 steps = (live + 15) / 16;
            u32 allowance = (1023 - cursor - live) / steps;
            if (allowance > K93_BATCH_INDEXES)
                allowance = K93_BATCH_INDEXES;
            if (allowance && (n == live || (READ_ONCE(defer_data_gc) &&
                                            data_gc_can_yield(controls, cursor, live + allowance)))) {
                rc = gc_copy_index(victim, live, n, controls, NULL);
                if (!rc) {
                    *foreground_indexes = allowance;
                    ++index_move_steps;
                    index_step_pages += n;
                }
                return rc;
            }
        }
        return reclaim_index(controls);
    }
    if (!READ_ONCE(pack_indexes) || block >= 1952 || used != 2 || spares != 2)
        return 0;
    active = get_unaligned_le16(context_capture + 8 * 8208 + 2 * block);
    /* Keep at least a quarter-block in each source and three quarters
     * occupied after packing. A hot stream with very few live windows
     * must not cause the consolidated block to be repeatedly moved. */
    if (active < 256 || cursor < active || cursor > 1023 - 256)
        return 0;
    if (k93_gc_select(context_capture, sizeof(context_capture), controls, &victim, &live) ||
        live < 256 || live > 1023 - cursor || active + live < 768)
        return 0;
    rc = reclaim_index(controls);
    /* Staging allocation fails before the first media write. The ordinary
     * append can still proceed using the two existing reserves. */
    if (rc == -ENOMEM)
        return 0;
    if (!rc) {
        ++index_packs;
        pr_info("k93-linux-nand: packed index block=%u moved=%u active_live=%u\n", victim, live, active);
    }
    return rc;
}
