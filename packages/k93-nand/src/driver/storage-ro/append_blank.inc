/* SPDX-License-Identifier: GPL-2.0-only */
/* Preflight every destination in this transaction; shared buses split a run. */
static struct pending_read append_blank_reads[K93_MAP_BATCH];
static unsigned append_blank_run_pages;
module_param(append_blank_run_pages, uint, 0444);

static int expect_blank_range(u32 first, unsigned count, unsigned limit)
{
    struct nw_location loc[K93_MAP_BATCH];
    if (!limit || limit > K93_MAP_BATCH || (count && count - 1 > U32_MAX - first))
        return -EIO;
    if (!READ_ONCE(blank_check))
        return 0;
    if (limit == 1) {
        for (unsigned i = 0; i < count; ++i)
            if (expect_blank(first + i))
                return -EIO;
        return 0;
    }
    while (count) {
        unsigned n = 0, suspect = 0;
        bool previous_scan, previous_probe;
        int rc;
        while (n < limit && n < count) {
            struct pending_read *r = &append_blank_reads[n];
            if (linux_destination(first + n, &loc[n]))
                return -EIO;
            if (n && loc[n].bus == loc[n-1].bus)
                break;
            r->loc.bank = loc[n].bank;
            r->loc.block = loc[n].block;
            r->page = loc[n].page;
            /* Classification checks the full wire buffer on each receive.
             * A non-erased payload is never consumed by this caller. */
            r->main = observed_record;
            r->meta = observed_record + 8192;
            ++n;
        }
        if (n < 2) {
            if (expect_blank(first))
                return -EIO;
            ++first;
            --count;
            continue;
        }
        previous_scan = checkpoint_scan;
        previous_probe = probing_blank;
        checkpoint_scan = probing_blank = true;
        rc = read_physical_run_report(append_blank_reads, n, K93_STORAGE_READ_ERASED, &suspect);
        if (rc == -EBADMSG)
            confirm_rejected_blank(first + suspect);
        probing_blank = previous_probe;
        checkpoint_scan = previous_scan;
        if (rc)
            return -EIO;
        for (unsigned i = 0; i < n; ++i)
            remember_blank(&blank_pages, &loc[i]);
        append_blank_run_pages += n;
        paired_blank_pages += n;
        first += n;
        count -= n;
    }
    return 0;
}

/* Called with the volume mutex held. Resolve any control-ring erase before
 * publishing the dirty marker in the old checkpoint. */
struct control_publication {
    bool rotate;
    struct nw_location lanes[4];
};

static int preflight_checkpoint(struct control_publication *publication)
{
    unsigned limit = READ_ONCE(pair_read) ? (READ_ONCE(stream_blank) ? K93_MAP_BATCH : 2) : 1;
    publication->rotate = pending->checkpoint_token / 1024 != selected_context_token / 1024;
    if (limit > 2 && !publication->rotate && pending->checkpoint_token == pending->marker_token + 1)
        return expect_blank_range(pending->marker_token, 12, limit);
    if (expect_blank(pending->marker_token))
        return -EIO;
    if (publication->rotate)
        return qualify_control_erase(pending->checkpoint_token, publication->lanes);
    return expect_blank_range(pending->checkpoint_token, 11, limit);
}
