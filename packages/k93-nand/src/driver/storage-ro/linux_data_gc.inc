/* SPDX-License-Identifier: GPL-2.0-only */
/* Data and index records share a checkpoint. Keep the old data block intact
 * until cold selection recovers the complete repaired map from flash. */
#include "../k93_data_gc.h"

static bool slice_data_gc;
static u32 data_move_steps;
module_param_named(slice_data_gc, slice_data_gc, bool, 0444);
module_param_named(data_move_steps, data_move_steps, uint, 0444);
static bool defer_data_gc = true;
module_param_named(defer_data_gc, defer_data_gc, bool, 0644);
static u32 data_reclaims, last_data_reclaimed = U32_MAX;
static u32 streamed_gc_verify_pages;
module_param_named(streamed_gc_verify_pages, streamed_gc_verify_pages, uint, 0444);
static u32 deferred_data_victim = U32_MAX, deferred_index_block = U32_MAX;
module_param_named(data_reclaims, data_reclaims, uint, 0444);
module_param_named(last_data_reclaimed, last_data_reclaimed, uint, 0444);

struct data_collection {
    u32 victim, live, nr_indexes, first_data, skipped_indexes;
    unsigned long start;
    u32 slot_lpn[1023];
    u16 window_index[976];
    struct gc_index_copy *indexes;
    struct k93_data_move *moves;
    u8 (*records)[K93_CHECKPOINT_RECORD_BYTES];
    u8 map_digest[32], payload_digest[32];
};

/* Match the old physical footer to the authoritative directory, including
 * references outside the Linux partition. Enumerating forward mappings also
 * detects references omitted from the footer or attributed to another LPN. */
static int find_live_data(struct data_collection *gc)
{
    u32 candidates[(976 + 31) / 32] = {};
    unsigned int slot, window, count = 0;
    u32 base = gc->victim * 1024;
    if (read_token(base + 1023, actions.data_footer, actions.data_footer + 8192) ||
        actions.data_footer[8192] != 0x1c)
        return -EIO;
    for (slot = 0; slot < 1023; ++slot) {
        u32 lpn = context_word(actions.data_footer + 4 * slot);
        if (lpn < 1985640) {
            window = lpn / 2048;
            candidates[window / 32] |= 1u << (window % 32);
        }
    }
    memset(gc->slot_lpn, 0xff, sizeof(gc->slot_lpn));
    memset(gc->window_index, 0xff, sizeof(gc->window_index));
    for (window = 0; window < 976; ++window) {
        u32 index = context_word(directory + 4 * window);
        unsigned int offset;
        if (index == U32_MAX)
            continue;
        if (window * 2048 >= 1985640 || index / 1024 == gc->victim)
            return -EIO;
        if (!(candidates[window / 32] & (1u << (window % 32)))) {
            ++gc->skipped_indexes;
            continue;
        }
        if (read_token(index, source_index, source_index + 8192) ||
            source_index[8192] != 0x1e || context_word(source_index + 8204) != window * 2048)
            return -EIO;
        for (offset = 0; offset < 2048 && window * 2048 + offset < 1985640; ++offset) {
            u32 token = context_word(source_index + 4 * offset), slot = token % 1024;
            u32 lpn = window * 2048 + offset;
            if (token / 1024 != gc->victim)
                continue;
            if (slot >= 1023 || gc->slot_lpn[slot] != U32_MAX || count >= gc->live ||
                context_word(actions.data_footer + 4 * slot) != lpn)
                return -EIO;
            if (gc->window_index[window] == U16_MAX) {
                struct gc_index_copy *idx = &gc->indexes[gc->nr_indexes];
                gc->window_index[window] = gc->nr_indexes++;
                idx->window = window;
                idx->source = index;
                memcpy(idx->record, source_index, sizeof(idx->record));
            }
            gc->slot_lpn[slot] = lpn;
            ++count;
        }
        cond_resched();
    }
    return count == gc->live ? 0 : -EIO;
}

/* Retain the exact contents for a second physical comparison after both
 * publications. Relocation may update the sequence in the spare bytes. */
static int stage_data_records(struct data_collection *gc)
{
    struct sha256_state hash;
    u32 slot, n = 0;
    sha256_init(&hash);
    for (slot = 0; slot < 1023; ++slot) {
        u32 lpn = gc->slot_lpn[slot], src = gc->victim * 1024 + slot;
        struct gc_index_copy *idx;
        u8 *dest;
        if (lpn == U32_MAX)
            continue;
        idx = &gc->indexes[gc->window_index[lpn / 2048]];
        dest = gc->records[n];
        if (read_token(src, source_index, source_index + 8192) ||
            k93_data_gc_move(pending, gc->victim, lpn, src, idx->source,
                             idx->record, source_index, dest) ||
            pending->data_token != gc->first_data + n || expect_blank(pending->data_token) ||
            memcmp(dest, source_index, 8192))
            return -EIO;
        sha256_update(&hash, source_index + 8204, 4);
        sha256_update(&hash, source_index, 8192);
        gc->moves[n++] = (struct k93_data_move){lpn, src, pending->data_token};
    }
    sha256_final(&hash, gc->payload_digest);
    return n == gc->live ? 0 : -EIO;
}

/* Predict the map by changing only the known LPNs in the old indexes.
 * Compare that prediction with the generated index bytes and with the map
 * independently read from flash after each publication. */
static int stage_data_index_rows(struct data_collection *gc, struct map_hash *hash)
{
    u32 window, first = context_word(context_capture + 24) * 1024 +
                        get_unaligned_le16(context_capture + 0x70);
    bool batch = READ_ONCE(batch_gc_reads) && READ_ONCE(pair_read) && READ_ONCE(pair_gc);
    for (window = 0; window * 2048 < 1985640; ++window) {
        u32 token = context_word(directory + 4 * window);
        u32 bytes = 4 * min_t(u32, 2048, 1985640 - window * 2048);
        u16 number = gc->window_index[window];
        const u8 *row = source_index;
        if (batch && !(window % K93_MAP_BATCH) &&
            prefetch_map_windows(window, (1985640 + 2047) / 2048, U32_MAX, NULL, gc->window_index))
            return -EIO;
        if (number != U16_MAX) {
            struct gc_index_copy *idx = &gc->indexes[number];
            unsigned int i;
            if (token != idx->source ||
                k93_data_gc_index(pending, window, token, idx->record, gc->moves, gc->live) ||
                pending->index_token != first + number || expect_blank(pending->index_token))
                return -EIO;
            idx->target = pending->index_token;
            memcpy(source_index, idx->record, 8192);
            for (i = 0; i < gc->live; ++i) {
                const struct k93_data_move *m = &gc->moves[i];
                if (m->lpn / 2048 == window) {
                    u8 *entry = source_index + 4 * (m->lpn % 2048);
                    if (context_word(entry) != m->source)
                        return -EIO;
                    put_unaligned_le32(m->target, entry);
                }
            }
            if (memcmp(source_index, pending->index, 8192))
                return -EIO;
            memcpy(idx->record, pending->index, sizeof(idx->record));
        } else if (token == U32_MAX) {
            memset(source_index, 0xff, bytes);
        } else {
            unsigned int i;
            if (batch)
                row = scan_rows[window % K93_MAP_BATCH];
            else if (read_token(token, source_index, source_index + 8192))
                return -EIO;
            if (row[8192] != 0x1e || context_word(row + 8204) != window * 2048)
                return -EIO;
            /* Verify the forward map even if the footer omitted this window.
             * Every reference to the victim must appear in a repaired index. */
            for (i = 0; i < 2048; ++i)
                if (context_word(row + 4 * i) / 1024 == gc->victim)
                    return -EIO;
        }
        map_hash_update(hash, row, bytes);
        cond_resched();
    }
    return k93_data_gc_finish_moves(pending, gc->victim) ? -EINVAL : 0;
}

static int stage_data_indexes(struct data_collection *gc)
{
    struct map_hash hash;
    int rc;
    map_hash_init(&hash);
    rc = stage_data_index_rows(gc, &hash);
    map_hash_finish(&hash, rc ? NULL : gc->map_digest);
    return rc;
}

static int verify_data_payloads(const struct data_collection *gc)
{
    bool batch = READ_ONCE(batch_gc_reads) && READ_ONCE(pair_read) && READ_ONCE(pair_gc);
    unsigned int i, first = 0;
    for (i = 0; i < gc->live; ++i) {
        const struct k93_data_move *m = &gc->moves[i];
        u32 window = m->lpn / 2048;
        unsigned number;
        if (m->lpn >= 1985640 || m->target != gc->first_data + i)
            return -EIO;
        number = gc->window_index[window];
        if (number >= gc->nr_indexes || gc->indexes[number].window != window ||
            context_word(gc->indexes[number].record + 4 * (m->lpn % 2048)) != m->target)
            return -EIO;
    }
    /* The map scan just matched each repaired index against a fresh NAND
     * read. Independently verify every byte of every destination payload. */
    while (first < gc->live) {
        unsigned n = 0;
        if (batch) {
            while (n < K93_MAP_BATCH && first + n < gc->live) {
                struct pending_read *r = &scan_reads[n];
                if (resolve_scan_page(gc->first_data + first + n, r))
                    return -EIO;
                if (n && scan_reads[n-1].loc.bank % 2 == r->loc.bank % 2)
                    break;
                r->main = scan_rows[n];
                r->meta = scan_rows[n] + 8192;
                ++n;
            }
        }
        if (n < 2) {
            n = 1;
            if (read_token(gc->first_data + first, scan_rows[0], scan_rows[0] + 8192))
                return -EIO;
        } else if (read_physical_run(scan_reads, n, K93_STORAGE_READ_DATA)) {
            return -EIO;
        }
        for (i = 0; i < n; ++i)
            if (memcmp(scan_rows[i], gc->records[first+i], sizeof(scan_rows[i])))
                return -EIO;
        if (n > 1)
            streamed_gc_verify_pages += n;
        first += n;
        cond_resched();
    }
    return 0;
}

static int evacuate_data(struct data_collection *gc, const u16 controls[3])
{
    struct control_publication pub;
    unsigned int i;
    int rc;
    gc->first_data = context_word(context_capture + 12) * 1024 +
                     get_unaligned_le16(context_capture + 0x6e);
    if (gc->first_data % 1024 + gc->live > 1023 ||
        k93_data_gc_begin(context_capture, sizeof(context_capture), selected_context_token,
                          controls, gc->victim, pending))
        return -EINVAL;
    gc->moves = kvmalloc_array(gc->live, sizeof(*gc->moves), GFP_NOIO);
    gc->records = kvmalloc_array(gc->live, sizeof(*gc->records), GFP_NOIO);
    gc->indexes = kvmalloc_array(min_t(u32, gc->live, 976), sizeof(*gc->indexes), GFP_NOIO);
    if (!gc->moves || !gc->records || !gc->indexes)
        return -ENOMEM;
    rc = find_live_data(gc);
    if (!rc && gc->nr_indexes > 1023U - get_unaligned_le16(context_capture + 0x70))
        return -EAGAIN;
    if (!rc)
        rc = stage_data_records(gc);
    if (!rc)
        rc = stage_data_indexes(gc);
    if (!rc)
        rc = preflight_checkpoint(&pub);
    if (rc)
        return rc;
    rc = append_record(pending->marker_token, pending->marker);
    if (!rc)
        rc = append_gc_copies(gc->first_data, gc->live, (const u8 *)gc->records);
    for (i = 0; !rc && i < gc->nr_indexes; ++i)
        rc = append_record(gc->indexes[i].target, gc->indexes[i].record);
    if (rc || publish_checkpoint(&pub) || gc_reopen_checkpoint()) {
        failed = true;
        return -EIO;
    }
    return 0;
}

#include "data_move_witness.inc"

static int release_data(struct data_collection *gc, const u16 controls[3])
{
    struct nw_location lanes[4];
    struct control_publication pub;
    u32 victim = gc->victim, moved = selected_context_token;
    u32 wear = context_word(context_capture + 7 * 8208 + 4 * victim);
    u8 digest[32];
    bool erase;
    bool held = moved_data.victim_key == victim + 1;
    bool retiring_copies = moved_data.victim_key && moved_data.pages && victim == moved_data.first / 1024;
    unsigned long copied = jiffies, qualified, erased;
    if (scan_index_map(victim, digest, NULL, gc->indexes, gc->nr_indexes) ||
        (gc->live && memcmp(digest, gc->map_digest, sizeof(digest))) || verify_data_payloads(gc) ||
        ((held || retiring_copies) && verify_moved_data()) ||
        qualify_unused_lanes(victim * 1024, lanes) ||
        k93_data_gc_begin(context_capture, sizeof(context_capture), selected_context_token,
                          controls, victim, pending) ||
        k93_data_gc_release(pending, victim) || preflight_checkpoint(&pub) ||
        gc_needs_erase(victim * 1024, &erase))
        goto stop;
    if (!gc->live)
        memcpy(gc->map_digest, digest, sizeof(digest));
    qualified = jiffies;
    if (erase && erase_verified_block(victim * 1024, lanes))
        goto stop;
    erased = jiffies;
    if (append_record(pending->marker_token, pending->marker) || publish_checkpoint(&pub) ||
        gc_reopen_checkpoint() || scan_index_map(U32_MAX, digest, NULL, gc->indexes, gc->nr_indexes) ||
        memcmp(digest, gc->map_digest, sizeof(digest)) || verify_data_payloads(gc) ||
        (held && verify_moved_data()))
        goto stop;
    if (retiring_copies)
        moved_data.pages = 0; /* This release independently proved this entire block unreferenced. */
    if (held)
        moved_data.victim_key = 0;
    ++data_reclaims;
    last_data_reclaimed = victim;
    pr_info("k93-linux-nand: reclaimed data block=%u moved=%u indexes=%u skipped_index_reads=%u first_data=%u move_checkpoint=%u release_checkpoint=%u erased_now=%u blank_pages=1024 wear=%u->%u map_sha256=%*phN payload_sha256=%*phN elapsed_ms=%u move_ms=%u qualify_ms=%u erase_verify_ms=%u release_ms=%u\n",
            victim, gc->live, gc->nr_indexes, gc->skipped_indexes, gc->first_data, moved, selected_context_token,
            erase, wear, context_word(context_capture + 7 * 8208 + 4 * victim),
            32, gc->map_digest, 32, gc->payload_digest, jiffies_to_msecs(jiffies - gc->start),
            jiffies_to_msecs(copied - gc->start), jiffies_to_msecs(qualified - copied),
            jiffies_to_msecs(erased - qualified), jiffies_to_msecs(jiffies - erased));
    return 0;
stop:
    failed = true;
    pr_err("k93-linux-nand: data block release stopped on block %u checkpoint %u\n",
           victim, selected_context_token);
    return -EIO;
}

/* Start collecting while the current tail can still absorb a victim. Once
 * the free pool is down to one reserve, collect as soon as a victim fits. */
static int maybe_reclaim_data(const u16 controls[3])
{
    struct data_collection *gc;
    u32 victim, live, remaining = 1023 - get_unaligned_le16(context_capture + 0x6e);
    u32 spares = context_word(context_capture + 36);
    int rc;
    if (k93_data_gc_select(context_capture, sizeof(context_capture), controls, &victim, &live))
        return !remaining && spares < 2 ? -ENOSPC : 0;
    /* A normal rollover consumes one spare. Above two, the new stream
     * can still roll once more before reaching the protected last block.
     * Give overwrites time to invalidate old pages while that room exists. */
    if (live && READ_ONCE(defer_data_gc) && spares > 2)
        return 0;
    if (live && spares >= 2 && remaining > 2 * live)
        return 0;
    if (live && victim == deferred_data_victim &&
        context_word(context_capture + 24) == deferred_index_block)
        return 0;
    if (!live && moved_data.victim_key == victim + 1 && moved_data.wait &&
        spares >= 2 && remaining > 1) {
        --moved_data.wait;
        return 0;
    }
    gc = kvzalloc(sizeof(*gc), GFP_NOIO);
    if (!gc)
        return -ENOMEM;
    gc->start = jiffies;
    gc->victim = victim;
    gc->live = live;
    if (live)
        rc = evacuate_data(gc, controls);
    else {
        sha256((const u8 *)"", 0, gc->payload_digest);
        rc = 0;
    }
    if (!rc) {
        if (slice_data_gc && live && !moved_data.victim_key && spares >= 2 && remaining > live + 1)
            rc = finish_data_move(gc);
        else
            rc = release_data(gc, controls);
        deferred_data_victim = U32_MAX;
    } else if (rc == -EAGAIN) {
        /* Let ordinary writes continue until the index allocator supplies
         * a new block with room for the repairs. */
        deferred_data_victim = victim;
        deferred_index_block = context_word(context_capture + 24);
        rc = 0;
    }
    kvfree(gc->indexes);
    kvfree(gc->records);
    kvfree(gc->moves);
    kvfree(gc);
    return rc;
}
