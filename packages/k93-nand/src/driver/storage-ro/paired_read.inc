/* SPDX-License-Identifier: GPL-2.0-only */
#include "read_bus_order.h"
static unsigned paired_read_pages;
module_param(paired_read_pages, uint, 0444);
static bool stream_read = true;
module_param(stream_read, bool, 0644);
static bool reorder_read = true;
module_param(reorder_read, bool, 0644);

/* DMA receives are serial until the volume transport supports two live buses.
 * They are confined to mapped data in ordinary block requests. */
static bool dma_read;
static unsigned dma_read_pages;
module_param(dma_read, bool, 0644);
module_param(dma_read_pages, uint, 0444);

static int receive_volume_page(const struct k93_vfl_entry *loc, u32 page, u8 *main, u8 *meta)
{
    u64 start = ktime_get_ns();
    int rc = k93_linux_receive(loc->bank, loc->block, page, main, meta);
    if (rc) {
        if (rc == -EBUSY)
            controller_retained = true;
        failed = true;
        return -EIO;
    }
    account_io(&read_data_time, start);
    ++dma_read_pages;
    return 0;
}

/* Fragment reads share the ordinary logical-page cache and identity checks. */
static int read_token_dma(u32 token, u8 *main, u8 meta[16])
{
    struct k93_vfl_entry loc;
    u32 page;
    if (k93_vfl_translate(&virtual_map, token, &loc, &page)) {
        failed = true;
        return -EIO;
    }
    return receive_volume_page(&loc, page, main, meta);
}

/* All scratch space belongs to the request currently holding the volume mutex. */
static struct pending_read requested_reads[K93_REQUEST_PAGES];
static struct pending_read ordered_reads[K93_REQUEST_PAGES];
static u32 requested_lpns[K93_REQUEST_PAGES];
static u8 requested_meta[K93_REQUEST_PAGES][16];

static int read_checked_run(unsigned count, const u8 *order)
{
    struct pending_read *reads = requested_reads;
    unsigned i;
    if (order) {
        for (i = 0; i < count; ++i)
            ordered_reads[i] = requested_reads[order[i]];
        reads = ordered_reads;
    }
    if (read_physical_run(reads, count, K93_STORAGE_READ_DATA))
        return -EIO;
    for (i = 0; i < count; ++i)
        if (k93_data_matches(reads[i].meta, requested_lpns[order ? order[i] : i]))
            return -EIO;
    paired_read_pages += count;
    return 0;
}

/* Each descriptor carries its logical destination even when another bus
 * supplies a later page first. Check the run before starting any serial tail. */
static int read_clustered_pages(unsigned count)
{
    u8 slots[2][K93_REQUEST_PAGES], order[K93_REQUEST_PAGES];
    unsigned sizes[2] = {}, i, paired;
    for (i = 0; i < count; ++i) {
        unsigned bus = requested_reads[i].loc.bank % 2;
        slots[bus][sizes[bus]++] = i;
    }
    paired = order_read_slots(slots[0], sizes[0], slots[1], sizes[1], order);
    if (paired && read_checked_run(paired, order))
        return -EIO;
    for (i = paired; i < count; ++i) {
        unsigned slot = order[i];
        struct pending_read *r = &requested_reads[slot];
        if (read_physical(r->loc.bank, r->loc.block, r->page, 0, r->main, r->meta)
            != K93_STORAGE_READ_DATA || k93_data_matches(r->meta, requested_lpns[slot]))
            return -EIO;
    }
    return 0;
}

/* Inspect only the requested range. A dirty or cached page belongs to the
 * ordinary read path, even when a later clean page could use the other bus. */
static int read_requested_run(u32 relative, unsigned limit, u8 *dst)
{
    u32 window = U32_MAX, index = U32_MAX;
    unsigned count, mapped = 0;
    int index_result = 0, rc;
    bool stream = READ_ONCE(stream_read);
    bool dma = READ_ONCE(dma_read);
    bool reorder = dma || (stream && READ_ONCE(reorder_read));
    bool clustered = false;
    if ((!directory_ready && !recovery_ready) || !volume_partition.valid ||
        (recovery_ready && !reorder))
        return 0;
    limit = min_t(unsigned, limit, (stream || dma) ? K93_REQUEST_PAGES : 2);
    for (count = 0; count < limit; ++count) {
        struct pending_read *r = &requested_reads[mapped];
        u32 lpn, token;
        if (dirty_page(relative + count))
            break;
        if (k93_lwvm_system_lpn(&volume_partition, relative + count, &lpn))
            goto bad;
        if (cached_data == lpn || (count && lpn / 2048 != window))
            break;
        window = lpn / 2048;
        if (recovery_ready) {
            if (lpn >= recovered_map.logical_pages)
                goto bad;
            token = recovered_map.tokens[lpn];
            rc = token == U32_MAX ? K93_MAP_UNMAPPED : 0;
            if (!rc && token >= recovered_map.virtual_blocks * recovered_map.pages_per_block)
                goto bad;
        } else {
            if (!count)
                index_result = k93_index_token(directory, directory_meta, lpn, &index);
            rc = index_result ? index_result : mapped_data_token(index, lpn, &token);
        }
        if (rc == K93_MAP_UNMAPPED) {
            if (!reorder || !linux_partition)
                break;
            memset(dst + count * 8192, 0, 8192);
            continue;
        }
        if (rc || k93_vfl_translate(&virtual_map, token, &r->loc, &r->page))
            goto bad;
        if (mapped && requested_reads[mapped-1].loc.bank % 2 == r->loc.bank % 2) {
            if (!reorder)
                break;
            clustered = true;
        }
        requested_lpns[mapped] = lpn;
        r->main = dst + count * 8192;
        r->meta = requested_meta[mapped++];
    }
    if (dma) {
        for (unsigned i = 0; i < mapped; ++i) {
            struct pending_read *r = &requested_reads[i];
            if (receive_volume_page(&r->loc, r->page, r->main, r->meta) ||
                k93_data_matches(r->meta, requested_lpns[i]))
                goto bad;
        }
        return count;
    }
    if (count < 2)
        return 0;
    if (mapped > 1 && !clustered)
        rc = read_checked_run(mapped, NULL);
    else
        rc = mapped ? read_clustered_pages(mapped) : 0;
    if (rc)
        goto bad;
    return count;
bad:
    failed = true;
    return -EIO;
}
