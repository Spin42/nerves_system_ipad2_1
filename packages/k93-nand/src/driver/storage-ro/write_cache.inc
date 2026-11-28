// SPDX-License-Identifier: GPL-2.0-only
/* The queue advertises a volatile write cache. Every barrier drains earlier
 * pages through the verified CX01 publisher under the same lock as reads. */
#include "write_cache.h"
static struct k93_cached_page *write_pages;
static unsigned dirty_pages, flush_requests, fua_requests;
static bool writeback = true, stopping, notifier_active;
static int cache_error;
static bool defer_partial;
static unsigned partial_merges, covered_pages;
module_param(defer_partial, bool, 0444);
module_param(partial_merges, uint, 0444);
module_param(covered_pages, uint, 0444);
module_param(writeback, bool, 0444);
module_param(dirty_pages, uint, 0444);
module_param(flush_requests, uint, 0444);
module_param(fua_requests, uint, 0444);

static void background_flush(struct work_struct *work);
static DECLARE_DELAYED_WORK(cache_flush_work, background_flush);

static u32 sector_mask(unsigned within, unsigned length)
{
    return ((1u << (length / 512)) - 1) << (within / 512);
}

/* Only staged sectors may be returned or committed until the missing bytes
 * have been read from the current mapping under the same volume mutex. */
static int complete_cached_page(struct k93_cached_page *page)
{
    unsigned sector;
    if (page->valid_sectors == K93_ALL_SECTORS)
        return 0;
    if (logical_page(page->relative))
        return -EIO;
    ++partial_merges;
    page->unchanged = true;
    for (sector = 0; sector < 16; ++sector) {
        unsigned offset = sector * 512;
        if (!(page->valid_sectors & (1u << sector)))
            memcpy(page->data + offset, data_page + offset, 512);
        else if (page->unchanged && memcmp(page->data + offset, data_page + offset, 512))
            page->unchanged = false;
    }
    page->valid_sectors = K93_ALL_SECTORS;
    return 0;
}

static int read_cached_range(struct k93_cached_page *page, unsigned within, unsigned length)
{
    u32 mask = sector_mask(within, length);
    return (page->valid_sectors & mask) == mask ? 0 : complete_cached_page(page);
}

static int prepare_dirty_pages(void)
{
    unsigned i, keep = 0;
    for (i = 0; i < dirty_pages; ++i)
        if (complete_cached_page(&write_pages[i]))
            return -EIO;
    for (i = 0; i < dirty_pages; ++i) {
        if (write_pages[i].unchanged)
            continue;
        if (i != keep)
            write_pages[keep] = write_pages[i];
        ++keep;
    }
    dirty_pages = keep;
    return 0;
}

static int drain_write_cache(void)
{
    unsigned offset = 0;
    int rc = failed ? -EIO : cache_error;
    if (rc || !dirty_pages)
        return rc;
    rc = prepare_dirty_pages();
    while (!rc && offset < dirty_pages) {
        unsigned written = 0;
        rc = linux_commit_pages(write_pages + offset, dirty_pages - offset, &written);
        if (rc)
            break;
        if (!written || written > dirty_pages - offset) {
            rc = -EIO;
            break;
        }
        offset += written;
    }
    dirty_pages -= offset;
    if (!dirty_pages) {
        cancel_delayed_work(&cache_flush_work);
        module_put(THIS_MODULE);
        return 0;
    }
    /* Keep acknowledged bytes over an allocation failure. A later flush
     * only submits pages beyond the last successful checkpoint. */
    if (offset)
        memmove(write_pages, write_pages + offset, dirty_pages * sizeof(*write_pages));
    if (!failed && rc == -ENOMEM) {
        schedule_delayed_work(&cache_flush_work, HZ);
    } else {
        cache_error = rc;
        pr_err("k93-linux-nand: write cache drain failed (%d), retaining %u pages\n", rc, dirty_pages);
    }
    return rc;
}

static void background_flush(struct work_struct *work)
{
    mutex_lock(&lock);
    drain_write_cache();
    mutex_unlock(&lock);
}

static struct k93_cached_page *dirty_page(u32 relative)
{
    unsigned i;
    for (i = 0; i < dirty_pages; ++i)
        if (write_pages[i].relative == relative)
            return &write_pages[i];
    return NULL;
}

static int stage_write(u32 relative, u32 within, const u8 *src, u32 length)
{
    struct k93_cached_page *page = dirty_page(relative);
    u32 mask = sector_mask(within, length);
    if (!page) {
        if (dirty_pages == K93_CACHE_PAGES) {
            int rc = drain_write_cache();
            if (rc)
                return rc;
        }
        page = &write_pages[dirty_pages];
        page->valid_sectors = 0;
        if (!defer_partial && length != sizeof(page->data)) {
            if (logical_page(relative))
                return -EIO;
            if (!memcmp(data_page + within, src, length))
                return 0;
            memcpy(page->data, data_page, sizeof(page->data));
            page->valid_sectors = K93_ALL_SECTORS;
        }
        page->relative = relative;
        if (!dirty_pages) {
            __module_get(THIS_MODULE);
            schedule_delayed_work(&cache_flush_work, HZ);
        }
        ++dirty_pages;
    }
    if (page->valid_sectors && page->valid_sectors != K93_ALL_SECTORS &&
        (page->valid_sectors | mask) == K93_ALL_SECTORS)
        ++covered_pages;
    page->valid_sectors |= mask;
    page->unchanged = false;
    memcpy(page->data + within, src, length);
    return 0;
}

static int linux_write_request(struct request *rq)
{
    struct req_iterator iter;
    struct bio_vec bv;
    u64 offset = (u64)blk_rq_pos(rq) * 512;
    u32 len = blk_rq_bytes(rq), done = 0;
    bool durable = (rq->cmd_flags & REQ_FUA) || stopping || !blk_queue_write_cache(rq->q);
    if (readonly_recovery)
        return -EROFS;
    if (req_op(rq) == REQ_OP_FLUSH) {
        ++flush_requests;
        return drain_write_cache();
    }
    if (failed || cache_error)
        return failed ? -EIO : cache_error;
    if (req_op(rq) != REQ_OP_WRITE)
        return -EOPNOTSUPP;
    if (!len || len > sizeof(xfer) || len % 512 ||
        len > volume_partition.bytes || offset > volume_partition.bytes - len)
        return -ERANGE;
    if (rq->cmd_flags & REQ_PREFLUSH) {
        int rc = drain_write_cache();
        if (rc)
            return rc;
    }
    rq_for_each_segment(bv, rq, iter) {
        if (bv.bv_len > len - done)
            return -EINVAL;
        memcpy_from_bvec(xfer + done, &bv);
        done += bv.bv_len;
    }
    if (done != len)
        return -EINVAL;
    for (done = 0; done < len;) {
        u32 within = offset % 8192;
        u32 n = min(len - done, 8192 - within);
        int rc = stage_write(offset / 8192, within, xfer + done, n);
        if (rc)
            return rc;
        done += n;
        offset += n;
    }
    if (rq->cmd_flags & REQ_FUA)
        ++fua_requests;
    if (durable)
        return drain_write_cache();
    return 0;
}

static void linux_disk_release(struct gendisk *unused)
{
    mutex_lock(&lock);
    drain_write_cache();
    seal_frontier();
    mutex_unlock(&lock);
}

static int shutdown_cache(struct notifier_block *nb, unsigned long event, void *arg)
{
    int rc;
    mutex_lock(&lock);
    stopping = true;
    rc = drain_write_cache();
    seal_frontier();
    if (rc && dirty_pages)
        pr_err("k93-linux-nand: shutdown with %u uncommitted pages, first volume page %u, error %d\n",
               dirty_pages, write_pages[0].relative, rc);
    mutex_unlock(&lock);
    return NOTIFY_DONE;
}
static struct notifier_block cache_notifier = { .notifier_call = shutdown_cache };
