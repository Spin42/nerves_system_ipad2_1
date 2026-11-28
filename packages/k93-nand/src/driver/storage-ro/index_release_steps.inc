/* SPDX-License-Identifier: GPL-2.0-only */
/* Run under the volume lock. Normal appends are copy-on-write and can
 * publish a new directory between steps. Capture the final versions at
 * erase time, then re-read those exact physical records before release. */
#define K93_INDEX_AUDIT_ROWS 64
static unsigned index_audit_steps, index_audit_rows, index_audit_erases;
module_param(index_audit_erases, uint, 0444);
module_param(index_audit_steps, uint, 0444);
module_param(index_audit_rows, uint, 0444);

static int read_audit_row(u32 window, u32 token, u8 digest[32])
{
    u32 victim = index_audit.victim;
    if (token >= 1952 * 1024 || token % 1024 == 1023 || token / 1024 == victim ||
        read_token(token, observed_record, observed_record + 8192) ||
        observed_record[8192] != 0x1e || context_word(observed_record + 8204) != window * 2048)
        return -EIO;
    for (unsigned i = 0; i < 2048; ++i) {
        u32 data = context_word(observed_record + 4 * i);
        if (data != U32_MAX && (data / 1024 == victim || data >= 1952 * 1024))
            return -EIO;
    }
    sha256(observed_record, sizeof(observed_record), digest);
    ++index_audit_rows;
    cond_resched();
    return 0;
}

static int prepare_zero_release(const u16 controls[3], struct control_publication *pub)
{
    return k93_gc_begin_zero(context_capture, sizeof(context_capture), selected_context_token,
                             controls, index_audit.victim, pending) ||
           k93_gc_release(pending, index_audit.victim) ||
           memcmp(pending->checkpoint[4], directory, 8192) || preflight_checkpoint(pub) ? -EIO : 0;
}

static int index_release_step(u32 victim, const u16 controls[3])
{
    struct control_publication pub;
    struct nw_location lanes[4];
    u32 wear;
    unsigned reads = 0;
    /* With just two data spares, foreground writes must share the index
     * tail with the next data collection. Finish the same checks in fewer
     * publications while retaining a bounded number of reads per step. */
    unsigned row_budget = context_word(context_capture + 36) == 2 ?
                          2 * K93_INDEX_AUDIT_ROWS : K93_INDEX_AUDIT_ROWS;
    bool erase;
    if (victim >= 1952)
        goto stop;
    wear = context_word(context_capture + 7 * 8208 + 4 * victim);
    if (index_audit.phase == AUDIT_IDLE) {
        memset(index_audit.row, 0xff, sizeof(index_audit.row));
        index_audit.victim = victim;
        index_audit.wear = wear;
        index_audit.cursor = 0;
        index_audit.phase = AUDIT_BEFORE_ERASE;
    }
    if (index_audit.victim != victim || index_audit.wear != wear ||
        context_capture[5 * 8208 + victim] != 0x40 ||
        get_unaligned_le16(context_capture + 8 * 8208 + 2 * victim) ||
        get_unaligned_le16(context_capture + 9 * 8208 + 2 * victim))
        goto stop;
    ++index_audit_steps;
    if (index_audit.phase == AUDIT_BEFORE_ERASE) {
        for (unsigned w = 0; w < 976; ++w) {
            u32 token = context_word(directory + 4 * w);
            if (token == index_audit.row[w].token)
                continue;
            if (token != U32_MAX) {
                if (reads == row_budget)
                    return 0;
                if (read_audit_row(w, token, index_audit.row[w].hash))
                    goto stop;
                ++reads;
            }
            index_audit.row[w].token = token;
        }
        /* Allow a full scan slice to finish apart from the four-lane
         * erase. Reconcile any intervening appends on the next call. */
        if (reads > K93_BATCH_INDEXES)
            return 0;
        if (qualify_unused_lanes(victim * 1024, lanes) || prepare_zero_release(controls, &pub) ||
            gc_needs_erase(victim * 1024, &erase) || (erase && erase_verified_block(victim * 1024, lanes)))
            goto stop;
        if (erase)
            ++index_audit_erases;
        index_audit.phase = AUDIT_AFTER_ERASE;
        return 0;
    }
    while (index_audit.cursor < 976) {
        u32 w = index_audit.cursor, token = index_audit.row[w].token;
        if (token != U32_MAX) {
            u8 digest[32];
            if (reads == row_budget)
                return 0;
            if (read_audit_row(w, token, digest) || memcmp(digest, index_audit.row[w].hash, 32))
                goto stop;
            ++reads;
        }
        ++index_audit.cursor;
    }
    /* Recheck exclusion in the current directory as normal appends may
     * now name newer pages. The release must preserve that whole directory. */
    if (check_index_references(victim) || prepare_zero_release(controls, &pub) ||
        append_record(pending->marker_token, pending->marker) || publish_checkpoint(&pub) ||
        gc_reopen_checkpoint())
        goto stop;
    index_audit.phase = AUDIT_IDLE;
    ++index_reclaims;
    last_reclaimed = victim;
    return 0;
stop:
    failed = true;
    pr_err("k93-linux-nand: index release audit stopped on block %u phase %u window %u\n",
           victim, index_audit.phase, index_audit.cursor);
    return -EIO;
}
