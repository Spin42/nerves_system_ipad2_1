/* SPDX-License-Identifier: GPL-2.0-only */
/* Re-create a foreground append from its marked predecessor and independently
 * read stream records. The candidate header was issued only after the producer
 * verified every data/index write. Never reprogram an occupied page. */
static int match_recovery_record(u32 token, const u8 *expected)
{
    int rc = read_token(token, observed_record, observed_record + 8192);
    if (rc == K93_STORAGE_READ_ERASED)
        return -EROFS;
    if (rc != K93_STORAGE_READ_DATA)
        return -EIO;
    return memcmp(observed_record, expected, 8208) ? -EROFS : 0;
}

#include "checkpoint_gc_recovery.inc"

static bool in_linux_partition(u32 lpn)
{
    if (!volume_partition.valid || !volume_partition.chunk_pages)
        return false;
    for (u32 i = 0; i < volume_partition.chunk_count; ++i) {
        u32 chunk = volume_partition.chunk_pages;
        if (volume_partition.physical_chunk[i] == lpn / chunk)
            return i * chunk + lpn % chunk < volume_partition.page_count;
    }
    return false;
}

static int reconstruct_append(struct k93_clean_update *update, u32 target, u32 base, u32 end,
                              bool early_index, bool *index_missing)
{
    u16 controls[3];
    u32 count, old_cursor, group = 0, previous_window = U32_MAX;
    u32 start = selected_context_token;
    int rc;

    old_cursor = base == context_word(context_capture + 12) ? get_unaligned_le16(context_capture + 0x6e) : 0;
    if (base == context_word(context_capture + 12) && end == old_cursor && start % 1024 <= 1001 &&
        target == start + 11) {
        prepare_unchanged_checkpoint(update, start);
        return 0;
    }
    if (base >= 1952 || end > 1023 || end <= old_cursor || end - old_cursor > K93_CACHE_PAGES)
        return -EROFS;
    count = end - old_cursor;
    for (unsigned i = 0; i < 3; ++i)
        controls[i] = get_unaligned_le16(vfl_snapshot + 0x54 + 2 * i);

    for (unsigned i = 0; i < count; ++i) {
        u32 token = base * 1024 + old_cursor + i, lpn, window, source;
        struct k93_program_page *encoded = i ? &extra_pages[i - 1] : &update->data;
        rc = read_token(token, vfl_scratch, vfl_scratch_meta);
        if (rc)
            return rc == K93_STORAGE_READ_ERASED ? -EROFS : -EIO;
        lpn = context_word(vfl_scratch_meta + 12);
        if (lpn >= DR_PAGES || !in_linux_partition(lpn) || vfl_scratch_meta[0] != 0)
            return -EROFS;
        window = lpn / 2048;
        source = context_word(context_capture + 4 * 8208 + 4 * window);
        if (window != previous_window) {
            if (i) {
                rc = match_recovery_record(update->index_token + group, update->index);
                if (rc)
                    return rc;
                ++group;
            }
            if (source == U32_MAX)
                memset(source_index, 0xff, sizeof(source_index));
            else if (read_token(source, source_index, source_index + 8192))
                return -EIO;
        }
        if (!i) {
            if (early_index) {
                u32 rejected =
                    context_word(context_capture + 24) * 1024 + get_unaligned_le16(context_capture + 0x70);
                rc = k93_prepare_index_tail_update(&virtual_map, context_capture, sizeof(context_capture),
                                                   start, lpn, source, source_index, sizeof(source_index),
                                                   vfl_scratch, 8192, update, controls, &actions, rejected);
            } else
                rc = k93_prepare_volume_update(&virtual_map, context_capture, sizeof(context_capture), start,
                                               lpn, source, source_index, sizeof(source_index), vfl_scratch,
                                               8192, update, controls, &actions);
            if (!rc && (update->data_token != token || update->checkpoint_token != target ||
                        (actions.count != 2 && count != 1)))
                return -EROFS;
        } else if (window == previous_window) {
            rc = k93_extend_volume_update(&virtual_map, update, lpn, vfl_scratch, encoded);
        } else {
            if (group >= K93_BATCH_INDEXES)
                return -EROFS;
            rc = k93_batch_next_index(&virtual_map, update, lpn, source, source_index, token,
                                      update->index_token + group, vfl_scratch, encoded);
        }
        if (rc || memcmp(encoded->main, vfl_scratch, 8192) || memcmp(encoded->metadata, vfl_scratch_meta, 16))
            return -EROFS;
        previous_window = window;
    }
    rc = match_recovery_record(update->index_token + group, update->index);
    if (rc == -EROFS && index_missing &&
        read_token(update->index_token + group, observed_record, observed_record + 8192) ==
            K93_STORAGE_READ_ERASED) {
        *index_missing = true;
        rc = 0;
    }
    for (unsigned i = 0; !rc && i < actions.count; ++i) {
        const struct k93_block_action *a = actions.ops + i;
        if (a->kind == K93_DATA_FOOTER || a->kind == K93_INDEX_FOOTER)
            rc = match_recovery_record(a->token, a->kind == K93_DATA_FOOTER ? actions.data_footer
                                                                            : actions.index_footer);
        else if (a->kind != K93_APPEND_DATA && a->kind != K93_APPEND_INDEX)
            return -EROFS;
    }
    return rc;
}

static void set_checkpoint_generation(u8 checkpoint[10][K93_CHECKPOINT_RECORD_BYTES], u64 generation)
{
    for (unsigned i = 0; i < 10; ++i)
        put_unaligned_le64((generation << 16) | 0x1f, checkpoint[i] + 8192);
}

static u64 record_sequence(const u8 *meta)
{
    return get_unaligned_le64(meta) >> 16 & 0xffffffffffffULL;
}

/* A frontier is a run of verified appends after one dirty marker, with the
 * checkpoint deferred. Each group is the data rows of one mapping window
 * followed by its index row, in sequence order. Re-encode every group from
 * its predecessor and require the media to match. Only the index row of the
 * final group may be absent, and only after a complete group; it is then
 * programmed from the matched data rows. On return the
 * update holds the checkpoint that seals the whole frontier, and
 * context_capture is the marked predecessor again. */
static int replay_frontier(struct k93_clean_update *update, u32 target, u32 base, u32 end)
{
    static u8 predecessor[sizeof(context_capture)], first_marker[K93_CHECKPOINT_RECORD_BYTES];
    u64 generation = (get_unaligned_le64(context_capture + 8192) >> 16) + 1;
    unsigned groups = 0;
    int rc = 0;

    /* A rollover or an unchanged marker is a single transaction. */
    if (context_word(context_capture + 12) != base || get_unaligned_le16(context_capture + 0x6e) == end)
        return reconstruct_append(update, target, base, end, false, NULL);
    memcpy(predecessor, context_capture, sizeof(predecessor));
    for (;;) {
        u32 cursor = get_unaligned_le16(context_capture + 0x6e);
        u32 index_token = context_word(context_capture + 24) * 1024 + get_unaligned_le16(context_capture + 0x70);
        u32 count = 0;
        bool missing = false;
        int status;

        if (context_word(context_capture + 12) != base || cursor > end) {
            rc = -EROFS;
            break;
        }
        if (cursor == end)
            break;
        status = read_token(index_token, observed_record, observed_record + 8192);
        if (status == K93_STORAGE_READ_DATA) {
            u64 limit = record_sequence(observed_record + 8192);
            if (observed_record[8192] != 0x1e) {
                rc = -EROFS;
                break;
            }
            while (cursor + count < end) {
                status = read_token(base * 1024 + cursor + count, vfl_scratch, vfl_scratch_meta);
                if (status != K93_STORAGE_READ_DATA) {
                    rc = status == K93_STORAGE_READ_ERASED ? -EROFS : -EIO;
                    break;
                }
                if (record_sequence(vfl_scratch_meta) >= limit)
                    break;
                ++count;
            }
        } else if (status == K93_STORAGE_READ_ERASED) {
            u32 window = U32_MAX;
            while (cursor + count < end) {
                status = read_token(base * 1024 + cursor + count, vfl_scratch, vfl_scratch_meta);
                if (status != K93_STORAGE_READ_DATA) {
                    rc = status == K93_STORAGE_READ_ERASED ? -EROFS : -EIO;
                    break;
                }
                if (count && context_word(vfl_scratch_meta + 12) / 2048 != window)
                    break;
                window = context_word(vfl_scratch_meta + 12) / 2048;
                ++count;
            }
        } else {
            rc = -EIO;
        }
        if (!rc && (!count || count > K93_CACHE_PAGES))
            rc = -EROFS;
        if (rc)
            break;
        rc = reconstruct_append(update, target, base, cursor + count, false, &missing);
        if (rc)
            break;
        if (!groups)
            memcpy(first_marker, update->marker, sizeof(first_marker));
        if (missing) {
            /* The matched data rows have no index yet. Nothing may follow them.
             * Directly after the marker they could also be a collector's copies;
             * only an established frontier identifies a foreground append. */
            if (!groups || cursor + count != end || actions.count != 2) {
                rc = -EROFS;
                break;
            }
            if (append_record(update->index_token, update->index)) {
                rc = -EIO;
                break;
            }
        }
        set_checkpoint_generation(update->checkpoint, generation);
        memcpy(context_capture, update->checkpoint, sizeof(context_capture));
        ++groups;
    }
    memcpy(context_capture, predecessor, sizeof(predecessor));
    if (rc)
        return rc;
    if (!groups)
        return -EROFS;
    memcpy(update->marker, first_marker, sizeof(first_marker));
    update->marker_token = selected_context_token + 10;
    return 0;
}

static int resume_checkpoint_records(u32 target, u32 base, u32 end, bool header_seen)
{
    struct k93_clean_update *update;
    struct dirty_counts *counts;
    unsigned missing = 0;
    int rc;

    update = kvzalloc(sizeof(*update), GFP_KERNEL);
    if (!update)
        return -ENOMEM;
    checkpoint_scan = true;
    bool early_index = header_seen &&
                       context_word(observed_record + 24) != context_word(context_capture + 24) &&
                       get_unaligned_le16(context_capture + 0x70) < 1023;
    rc = early_index ? reconstruct_append(update, target, base, end, true, NULL)
                     : replay_frontier(update, target, base, end);
    /* Stream rollovers are single transactions with their own actions. */
    if (rc == -EROFS && !early_index)
        rc = reconstruct_append(update, target, base, end, false, NULL);
    if (header_seen) {
        if (!rc)
            rc = match_recovery_record(target, update->checkpoint[0]);
        if (rc == -EROFS)
            rc = reconstruct_collection(update, target);
    }
    if (rc)
        goto out;
    rc = match_recovery_record(update->marker_token, update->marker);
    if (rc)
        goto out;
    for (unsigned i = 0; i < 10; ++i) {
        int result = read_token(target + i, observed_record, observed_record + 8192);
        if (result == K93_STORAGE_READ_ERASED) {
            missing |= 1U << i;
            continue;
        }
        if (result != K93_STORAGE_READ_DATA) {
            rc = -EIO;
            goto out;
        }
        /* Each bank must still be programmable in ascending physical order. */
        if (memcmp(observed_record, update->checkpoint[i], 8208) || (missing & (0x111U << (i % 4)))) {
            rc = -EROFS;
            goto out;
        }
    }
    if (!(missing & (1U << 9)) || (header_seen ? (missing & 1U) : missing != 0x3ffU)) {
        rc = -EROFS;
        goto out;
    }
    rc = verify_checkpoint_map((const u8 *)update->checkpoint, target);
    if (rc == -EUCLEAN)
        rc = -EROFS;
    if (rc)
        goto out;
    rc = capture_dirty_audit((const u8 *)update->checkpoint, target);
    if (rc)
        goto out;
    counts = kvzalloc(sizeof(*counts), GFP_KERNEL);
    if (!counts) {
        rc = -ENOMEM;
        goto out;
    }
    rc = k93_dirty_unchanged((const struct dirty_image *)dirty_snapshot, counts) ? -EROFS : 0;
    kvfree(counts);
    release_dirty_audit();
    if (rc)
        goto out;
    /* Ownership of the staging buffer records that recovery has begun writing.
     * Any failure from here requires another cold open. */
    pending = update;
    for (unsigned i = 0; i < 10; ++i) {
        if ((missing & (1U << i)) && append_record(target + i, update->checkpoint[i]))
            return -EIO;
    }
    context_recovery = false;
    rc = gc_reopen_checkpoint();
    if (rc)
        return rc;
    incomplete_checkpoint = false;
    vfree(recovered_map.tokens);
    recovered_map.tokens = NULL;
    recovery_ready = false;
    cached_index = cached_data = U32_MAX;
    volume_partition.valid = false;
    return 0;
out:
    kvfree(update);
    return rc;
}

static int recover_checkpoint(void)
{
    u32 base, end, cursor, target = selected_context_token + 11;
    int status;

    checkpoint_scan = true;
    if (incomplete_checkpoint) {
        if (read_token(interrupted_token, observed_record, observed_record + 8192))
            return -EIO;
        base = context_word(observed_record + 12);
        end = get_unaligned_le16(observed_record + 0x6e);
        return resume_checkpoint_records(interrupted_token, base, end, true);
    }
    /* Without a candidate header only resume within the same control and data
     * blocks. The index must reproduce exactly and the independent stream scan
     * must account for every staged row before publication can start. */
    base = context_word(context_capture + 12);
    cursor = get_unaligned_le16(context_capture + 0x6e);
    if (selected_context_token % 1024 > 1001 || cursor == 1023)
        return seal_unchanged_checkpoint();
    for (end = cursor; end < 1023; ++end) {
        status = read_token(base * 1024 + end, vfl_scratch, vfl_scratch_meta);
        if (status == K93_STORAGE_READ_ERASED)
            break;
        if (status != K93_STORAGE_READ_DATA)
            return -EIO;
        if (vfl_scratch_meta[0] != 0)
            return -EROFS;
    }
    if (end == cursor)
        return seal_unchanged_checkpoint();
    for (u32 t = target; t / 1024 == target / 1024; ++t) {
        status = read_token(t, observed_record, observed_record + 8192);
        if (status != K93_STORAGE_READ_ERASED)
            return status == K93_STORAGE_READ_DATA ? -EROFS : -EIO;
    }
    return resume_checkpoint_records(target, base, end, false);
}
