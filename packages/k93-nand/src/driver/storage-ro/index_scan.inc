/* SPDX-License-Identifier: GPL-2.0-only */
/* Consume each on-flash index once. A release uses the very same bytes to
 * check all references against the victim and to hash the logical map. */
struct staged_index_span {
    u32 victim, first, count;
    const u8 *records, *next_directory;
};

struct gc_index_copy {
    u32 window, source, target;
    u8 record[K93_CHECKPOINT_RECORD_BYTES];
};

#include "map_read_batch.inc"
#include "map_hash.inc"

/* The optional span is only for the pre-move digest. Its main bytes have
 * already been compared with the original physical pages. After either
 * publication the scan reads every mapped index from NAND again. For data
 * relocation, repaired[] is in directory order and names the exact physical
 * tokens and complete 8,208-byte records required in the new checkpoint. */
static int scan_map_rows(u32 excluded_block, struct map_hash *hash, const struct staged_index_span *span,
                         const struct gc_index_copy *repaired, unsigned nr_repaired)
{
    const u32 logical_pages = 1985640;
    unsigned checked = 0;
    u32 window, prefetched = U32_MAX;
    bool batch = READ_ONCE(batch_gc_reads) && READ_ONCE(pair_read) && READ_ONCE(pair_gc);
    for (window = 0; window < 976; ++window) {
        u32 token = context_word(directory + 4 * window);
        u32 base = window * 2048;
        u32 entries = base < logical_pages ? min_t(u32, 2048, logical_pages - base) : 0;
        const u8 *row = observed_record;
        if (batch && !(window % K93_MAP_BATCH) &&
            prefetch_map_windows(window, 976, excluded_block, span, NULL))
            return -EIO;
        if (token == U32_MAX) {
            if (checked < nr_repaired && repaired[checked].window == window)
                return -EIO;
            if (!hash || !entries)
                continue;
            memset(observed_record, 0xff, 4 * entries);
        } else {
            if (token / 1024 == excluded_block)
                return -EIO;
            if (span && token / 1024 == span->victim) {
                u32 dest = context_word(span->next_directory + 4 * window);
                if (dest < span->first || dest - span->first >= span->count)
                    return -EIO;
                row = span->records + (dest - span->first) * K93_CHECKPOINT_RECORD_BYTES;
            } else if (batch) {
                row = scan_rows[window % K93_MAP_BATCH];
            } else if (window == prefetched) {
                row = second_observed;
            } else {
                int rc = 1;
                if (window + 1 < 976) {
                    u32 next = context_word(directory + 4 * (window + 1));
                    if (next != U32_MAX && next / 1024 != excluded_block &&
                        (!span || next / 1024 != span->victim))
                        rc = read_gc_index_pair(token, next);
                }
                if (rc < 0)
                    return rc;
                if (!rc)
                    prefetched = window + 1;
                else if (read_token(token, observed_record, observed_record + 8192))
                    return -EIO;
            }
            if (row[8192] != 0x1e || context_word(row + 8204) != base)
                return -EIO;
            if (checked < nr_repaired && repaired[checked].window == window) {
                if (token != repaired[checked].target ||
                    memcmp(row, repaired[checked].record, K93_CHECKPOINT_RECORD_BYTES))
                    return -EIO;
                ++checked;
            }
            if (excluded_block != U32_MAX) {
                u32 i;
                for (i = 0; i < 2048; ++i)
                    if (context_word(row + 4 * i) / 1024 == excluded_block)
                        return -EIO;
            }
        }
        if (hash && entries)
            map_hash_update(hash, row, 4 * entries);
        cond_resched();
    }
    return checked == nr_repaired ? 0 : -EIO;
}

static int scan_index_map(u32 excluded_block, u8 *digest, const struct staged_index_span *span,
                          const struct gc_index_copy *repaired, unsigned nr_repaired)
{
    struct map_hash hash;
    int rc;
    if (!digest)
        return scan_map_rows(excluded_block, NULL, span, repaired, nr_repaired);
    map_hash_init(&hash);
    rc = scan_map_rows(excluded_block, &hash, span, repaired, nr_repaired);
    map_hash_finish(&hash, rc ? NULL : digest);
    return rc;
}

static int scan_live_indexes(u32 excluded_block, u8 *digest)
{
    return scan_index_map(excluded_block, digest, NULL, NULL, 0);
}
