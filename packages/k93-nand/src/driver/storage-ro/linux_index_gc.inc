/* SPDX-License-Identifier: GPL-2.0-only */
/* Reclaim a closed index block while holding the same mutex as block I/O. */
#include "../k93_index_gc.h"
static u32 index_reclaims, last_reclaimed = U32_MAX;
module_param_named(index_reclaims, index_reclaims, uint, 0444);
module_param_named(last_reclaimed, last_reclaimed, uint, 0444);

/* Relocating an index must preserve every physical data token in LPN order. */
static int gc_map_digest(u8 digest[32])
{
    return scan_live_indexes(U32_MAX, digest);
}

static int gc_reopen_checkpoint(void)
{
    int rc;
    context_ready = false;
    checkpoint_scan = true;
    rc = read_control_headers();
    checkpoint_scan = false;
    if (rc || !context_ready || context_recovery ||
        selected_context_token != pending->checkpoint_token ||
        memcmp(context_capture, pending->checkpoint, sizeof(context_capture)))
        return -EIO;
    return 0;
}

/* For a move-only publication, each changed window must name the exact
 * staged copy of its old index payload. Every other window must name its
 * original immutable index. The victim stays allocated across this step. */
static int check_move_directory(u32 victim, u32 first, u32 count, const u8 *copies)
{
    const u8 *next = pending->checkpoint[4];
    unsigned changes = 0;
    for (unsigned w = 0; w < 976; ++w) {
        u32 prev = context_word(directory + 4 * w);
        u32 dest = context_word(next + 4 * w);
        if (dest == prev)
            continue;
        if (prev / 1024 != victim || dest < first || dest - first >= count)
            return -EIO;
        const u8 *copy = copies + (dest - first) * K93_CHECKPOINT_RECORD_BYTES;
        if (copy[8192] != 0x1e || context_word(copy + 8204) != w * 2048)
            return -EIO;
        ++changes;
    }
    return changes == count && !memcmp(directory + 976 * 4, next + 976 * 4, 8192 - 976 * 4) ? 0 : -EIO;
}

/* Stage all checked physical copies before writing the dirty marker. */
static int gc_copy_index(u32 victim, u32 live, u32 limit, const u16 controls[3], u8 before[32])
{
    u32 slot, count = 0, found = 0, base = victim * 1024;
    u32 first = context_word(context_capture + 24) * 1024 + get_unaligned_le16(context_capture + 0x70);
    struct control_publication pub;
    struct staged_index_span span;
    u8 *copies;
    int rc = -EIO;

    if (!limit || limit > live || (before && limit != live) || live > 1023 || first % 1024 + live > 1023 ||
        k93_gc_begin(context_capture, sizeof(context_capture), selected_context_token,
                     controls, victim, pending))
        return -EINVAL;
    copies = kvmalloc_array(limit, K93_CHECKPOINT_RECORD_BYTES, GFP_NOIO);
    if (!copies)
        return -ENOMEM;
    if (read_token(base + 1023, actions.index_footer, actions.index_footer + 8192) ||
        actions.index_footer[8192] != 0x1d)
        goto done;
    for (slot = 0; slot < 1023; ++slot) {
        u32 lpn = context_word(actions.index_footer + 4 * slot);
        u32 token = base + slot;
        if (lpn == U32_MAX)
            continue;
        if (lpn >= 1985640 || lpn % 2048)
            goto done;
        if (context_word(directory + 4 * (lpn / 2048)) != token)
            continue;
        if (++found > live)
            goto done;
        if (count == limit)
            continue;
        if (read_token(token, source_index, source_index + 8192) ||
            k93_gc_move(pending, victim, lpn / 2048, token, source_index) ||
            memcmp(pending->index, source_index, 8192) ||
            pending->index_token != first + count || expect_blank(first + count))
            goto done;
        memcpy(copies + count * K93_CHECKPOINT_RECORD_BYTES, pending->index, K93_CHECKPOINT_RECORD_BYTES);
        ++count;
        cond_resched();
    }
    span = (struct staged_index_span){ .victim = victim, .first = first, .count = count,
        .records = copies, .next_directory = pending->checkpoint[4] };
    if (count != limit || found != live)
        goto done;
    if (before) {
        if (k93_gc_finish_moves(pending, victim) || scan_index_map(U32_MAX, before, &span, NULL, 0))
            goto done;
    } else if (k93_gc_check_moves(pending, victim, live - count) ||
               check_move_directory(victim, first, count, copies)) {
        goto done;
    }
    if (preflight_checkpoint(&pub))
        goto done;
    if (append_record(pending->marker_token, pending->marker))
        goto stop;
    if (append_gc_copies(first, count, copies))
        goto stop;
    if (publish_checkpoint(&pub) || gc_reopen_checkpoint())
        goto stop;
    if (!before) {
        /* The complete checkpoint just came back from the physical reader.
         * Reopen each replacement through that directory before returning. */
        for (slot = 0; slot < count; ++slot) {
            const u8 *copy = copies + slot * K93_CHECKPOINT_RECORD_BYTES;
            u32 window = context_word(copy + 8204) / 2048;
            if (window >= 976 || context_word(context_capture + 4 * K93_CHECKPOINT_RECORD_BYTES + 4 * window) != first + slot ||
                read_token(first + slot, observed_record, observed_record + 8192) ||
                memcmp(copy, observed_record, K93_CHECKPOINT_RECORD_BYTES))
                goto stop;
        }
    }
    rc = 0;
    goto done;
stop:
    failed = true;
done:
    kvfree(copies);
    return rc;
}

/* A zero-live checkpoint may have survived a completed erase. Verify the
 * entire block in that case. Distinguish a programmed page from a read error. */
static int gc_needs_erase(u32 first, bool *needed)
{
    u32 slot;
    for (slot = 0; slot < 1024; ++slot) {
        int status;
        checkpoint_scan = true;
        status = read_token(first + slot, observed_record, observed_record + 8192);
        checkpoint_scan = false;
        if (status == K93_STORAGE_READ_DATA) {
            *needed = true;
            return 0;
        }
        if (status != K93_STORAGE_READ_ERASED)
            return -EIO;
        cond_resched();
    }
    *needed = false;
    return 0;
}

static int reclaim_index(const u16 controls[3])
{
    struct control_publication pub;
    struct nw_location lanes[4];
    u8 before[32], after[32];
    u32 victim, live, moved_checkpoint, wear;
    unsigned long start = jiffies, copied, qualified, erased;
    bool erase;
    int rc;

    if (k93_gc_select(context_capture, sizeof(context_capture), controls, &victim, &live))
        return -ENOSPC;
    wear = context_word(context_capture + 7 * 8208 + 4 * victim);
    if (live) {
        rc = gc_copy_index(victim, live, live, controls, before);
        if (rc)
            return rc;
    }
    copied = jiffies;
    moved_checkpoint = selected_context_token;
    /* The live directory now comes from the published move checkpoint.
     * Independently scan every data and index reference before any erase. */
    if (qualify_unused_lanes(victim * 1024, lanes) || scan_live_indexes(victim, after) ||
        (live && memcmp(before, after, sizeof(before))) ||
        k93_gc_begin(context_capture, sizeof(context_capture), selected_context_token,
                     controls, victim, pending) ||
        k93_gc_release(pending, victim) || preflight_checkpoint(&pub) ||
        gc_needs_erase(victim * 1024, &erase))
        goto stop;
    if (!live)
        memcpy(before, after, sizeof(before));
    qualified = jiffies;
    if (erase && erase_verified_block(victim * 1024, lanes))
        goto stop;
    erased = jiffies;
    /* The zero-live checkpoint remains clean throughout the victim erase. */
    if (append_record(pending->marker_token, pending->marker) ||
        publish_checkpoint(&pub) || gc_reopen_checkpoint() || gc_map_digest(after) ||
        memcmp(before, after, sizeof(before)))
        goto stop;
    ++index_reclaims;
    last_reclaimed = victim;
    pr_info("k93-linux-nand: reclaimed index block=%u moved=%u move_checkpoint=%u release_checkpoint=%u erased_now=%u blank_pages=1024 wear=%u->%u map_sha256=%*phN elapsed_ms=%u move_ms=%u qualify_ms=%u erase_verify_ms=%u release_ms=%u\n",
            victim, live, moved_checkpoint, selected_context_token, erase, wear,
            context_word(context_capture + 7 * 8208 + 4 * victim), 32, after, jiffies_to_msecs(jiffies - start),
            jiffies_to_msecs(copied - start), jiffies_to_msecs(qualified - copied),
            jiffies_to_msecs(erased - qualified), jiffies_to_msecs(jiffies - erased));
    return 0;
stop:
    failed = true;
    pr_err("k93-linux-nand: index reclaim stopped on block %u at checkpoint %u\n",
           victim, selected_context_token);
    return -EIO;
}
