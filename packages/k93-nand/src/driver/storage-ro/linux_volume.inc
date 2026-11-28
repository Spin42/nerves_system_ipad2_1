/* SPDX-License-Identifier: GPL-2.0-only */
/* Synchronous CX01 publication. Validate block ownership against the live
 * native mappings before erasing a successor or advancing a checkpoint. */
#include "../k93_program.h"
#include "linux_program.h"

static struct k93_clean_update *pending;
static u8 source_index[8208], observed_record[8208];
static struct k93_block_actions actions;
static u32 commits, control_rollovers, data_rollovers, index_rollovers;
module_param_named(checkpoint_token, selected_context_token, uint, 0444);
module_param_named(control_rollovers, control_rollovers, uint, 0444);
module_param_named(commits, commits, uint, 0444);

static int write_position_get(char *buf, const struct kernel_param *kp)
{
    int length;
    mutex_lock(&lock);
    if (!context_ready)
        length = -ENODATA;
    else
        length = scnprintf(buf, PAGE_SIZE,
            "data=%u:%u index=%u:%u data_rollovers=%u index_rollovers=%u checkpoint=%u commits=%u\n",
            context_word(context_capture + 12), get_unaligned_le16(context_capture + 0x6e),
            context_word(context_capture + 24), get_unaligned_le16(context_capture + 0x70),
            data_rollovers, index_rollovers, selected_context_token, commits);
    mutex_unlock(&lock);
    return length;
}
static const struct kernel_param_ops write_position_ops = { .get = write_position_get };
module_param_cb(write_position, &write_position_ops, NULL, 0444);

/* Show the actual collector choices without exposing map contents. */
static int index_space_get(char *buf, const struct kernel_param *kp)
{
    int length;
    unsigned block;
    mutex_lock(&lock);
    if (!context_ready) {
        mutex_unlock(&lock);
        return -ENODATA;
    }
    length = scnprintf(buf, PAGE_SIZE, "index_free=%u data_free=%u active=%u cursor=%u",
                       context_word(context_capture + 40), context_word(context_capture + 36),
                       context_word(context_capture + 24), get_unaligned_le16(context_capture + 0x70));
    for (block = 0; block < 1952; ++block) {
        u8 cls = context_capture[5 * 8208 + block];
        if (cls == 0x20 || cls == 0x40)
            length += scnprintf(buf + length, PAGE_SIZE - length, " %u:%u", block,
                                get_unaligned_le16(context_capture + 8 * 8208 + 2 * block));
    }
    length += scnprintf(buf + length, PAGE_SIZE - length, "\n");
    mutex_unlock(&lock);
    return length;
}
static const struct kernel_param_ops index_space_ops = { .get = index_space_get };
module_param_cb(index_space, &index_space_ops, NULL, 0444);

static int linux_destination(u32 token, struct nw_location *loc)
{
    struct k93_vfl_entry entry;
    u32 page;
    if (k93_vfl_translate(&virtual_map, token, &entry, &page))
        return -EINVAL;
    *loc = (struct nw_location){.bank = entry.bank, .bus = entry.bank % 2,
                               .block = entry.block, .page = page};
    if (!k93_ppn_encode_row(entry.bank / 2, entry.block, page, 0, &loc->row) ||
        !nw_destination_valid(loc))
        return -EINVAL;
    return 0;
}

#include "blank_witness.h"
#include "stream_prefix.h"
static struct blank_witness blank_pages;
static unsigned int reused_blank_reads, reused_erased_pages, reused_erased_blocks;
module_param(reused_erased_pages, uint, 0444);
module_param(reused_erased_blocks, uint, 0444);
module_param(reused_blank_reads, uint, 0444);

#include "blank_probe.inc"

static int expect_blank(u32 token)
{
    struct nw_location loc;
    if (!READ_ONCE(blank_check))
        return 0;
    if (linux_destination(token, &loc))
        return -EIO;
    if (read_blank(token))
        return -EIO;
    remember_blank(&blank_pages, &loc);
    return 0;
}

static int consume_blank(u32 token, const struct nw_location *loc)
{
    forget_stream_prefix(token);
    if (take_blank(&blank_pages, loc))
        ++reused_blank_reads;
    else if (READ_ONCE(blank_check) && read_blank(token))
        return -EIO;
    forget_program_page(loc);
    return 0;
}

static int verify_record(u32 token, const u8 *record)
{
    if (read_token(token, observed_record, observed_record + 8192) ||
        memcmp(observed_record, record, sizeof(observed_record)))
        return -EIO;
    return 0;
}

static int append_record(u32 token, const u8 *record)
{
    struct nw_location loc;
    u64 start;
    if (linux_destination(token, &loc) || consume_blank(token, &loc))
        return -EIO;
    start = ktime_get_ns();
    if (k93_linux_program(&loc, record))
        return -EIO;
    account_io(&program_time, start);
    return verify_record(token, record);
}

static bool pair_program = true;
static bool pair_checkpoint = true;
static unsigned paired_data_pages, paired_checkpoint_pages;
module_param(pair_checkpoint, bool, 0644);
module_param(paired_checkpoint_pages, uint, 0444);
module_param(pair_program, bool, 0644);
module_param(paired_data_pages, uint, 0444);

static u8 second_observed[8208];
static unsigned paired_verify_pages, paired_blank_pages;
module_param(paired_verify_pages, uint, 0444);
module_param(paired_blank_pages, uint, 0444);

/* Both tokens have already been resolved under the volume mutex. A positive
 * result means the caller must read them serially on their shared bus. */
static int verify_page_pair(const struct nw_location loc[2], const u8 *first, const u8 *second)
{
    struct pending_read reads[2];
    u8 *observed[] = {observed_record, second_observed};
    bool previous_scan = checkpoint_scan;
    unsigned i;
    int rc;
    if (!READ_ONCE(pair_read) || loc[0].bus == loc[1].bus)
        return 1;
    for (i = 0; i < 2; ++i) {
        reads[i].loc.bank = loc[i].bank;
        reads[i].loc.block = loc[i].block;
        reads[i].page = loc[i].page;
        reads[i].main = observed[i];
        reads[i].meta = observed[i] + 8192;
    }
    checkpoint_scan = false;
    rc = read_physical_pair(reads, K93_STORAGE_READ_DATA);
    checkpoint_scan = previous_scan;
    if (rc)
        return rc;
    if (memcmp(first, observed[0], 8208) || memcmp(second, observed[1], 8208))
        return -EIO;
    paired_verify_pages += 2;
    return 0;
}

static int append_record_pair(u32 token, const u8 *first, const u8 *second, unsigned *paired_pages)
{
    int rc;
    struct nw_location loc[2];
    u64 start;
    if (linux_destination(token, &loc[0]) || linux_destination(token + 1, &loc[1]))
        return -EIO;
    if (loc[0].bus == loc[1].bus)
        return append_record(token, first) || append_record(token + 1, second) ? -EIO : 0;
    if (consume_blank(token, &loc[0]) || consume_blank(token + 1, &loc[1]))
        return -EIO;
    start = ktime_get_ns();
    if (k93_linux_program_pair(loc, first, second))
        return -EIO;
    account_io(&program_time, start);
    ++program_time.calls; /* Two pages share one wall-clock interval. */
    rc = verify_page_pair(loc, first, second);
    if (rc < 0 || (rc > 0 && (verify_record(token, first) || verify_record(token + 1, second))))
        return -EIO;
    *paired_pages += 2;
    return 0;
}

static bool pair_gc = true;
static unsigned paired_gc_copy_pages, paired_gc_map_pages;
module_param(pair_gc, bool, 0644);
module_param(paired_gc_copy_pages, uint, 0444);
module_param(paired_gc_map_pages, uint, 0444);

#include "gc_copy_io.inc"

/* A positive result leaves same-bus pages for serial reads. Index records
 * may represent any partition, so use the ordinary read-side VFL mapping. */
static int read_gc_index_pair(u32 first, u32 second)
{
    struct pending_read reads[2];
    u32 tokens[] = {first, second};
    u8 *buffers[] = {observed_record, second_observed};
    unsigned i;
    if (!READ_ONCE(pair_gc) || !READ_ONCE(pair_read))
        return 1;
    for (i = 0; i < 2; ++i) {
        if (k93_vfl_translate(&virtual_map, tokens[i], &reads[i].loc, &reads[i].page))
            return -EIO;
        reads[i].main = buffers[i];
        reads[i].meta = buffers[i] + 8192;
    }
    if (reads[0].loc.bank % 2 == reads[1].loc.bank % 2)
        return 1;
    if (read_physical_pair(reads, K93_STORAGE_READ_DATA))
        return -EIO;
    paired_gc_map_pages += 2;
    return 0;
}

static bool batch_gc_reads = true, stream_blank;
module_param(stream_blank, bool, 0644);
static unsigned verified_blank_blocks, verify_blank_ms;
module_param(verified_blank_blocks, uint, 0444);
module_param(verify_blank_ms, uint, 0444);
module_param(batch_gc_reads, bool, 0644);
static int resolve_scan_page(u32 token, struct pending_read *read)
{
    return k93_vfl_translate(&virtual_map, token, &read->loc, &read->page);
}

/* The stored live counts are checked in the encoder. Before granting erase
 * access, independently inspect the native directory and every live index.
 * A damaged class or stale count must never turn a data block into a victim. */
static int qualify_unused_lanes(u32 first, struct nw_location lanes[4])
{
    u32 block = first / 1024, i, j;
    if (first % 1024 || block >= virtual_map.virtual_blocks)
        return -EINVAL;
    for (i = 0; i < 4; ++i) {
        if (linux_destination(first + i, &lanes[i]) || lanes[i].page != 0)
            return -EINVAL;
        for (j = 0; j < virtual_map.count; ++j) {
            const struct k93_vfl_entry *entry = &virtual_map.entries[j];
            if (entry->bank == lanes[i].bank && entry->block == lanes[i].block && j != 4 * block + i)
                return -EINVAL;
        }
    }
    return 0;
}

#include "index_scan.inc"
#include "erase_references.inc"
#include "index_release_state.h"

static int qualify_unused_block(u32 first, struct nw_location lanes[4])
{
    if (qualify_unused_lanes(first, lanes))
        return -EINVAL;
    return cache_erase_refs ? check_index_references(first / 1024) : scan_live_indexes(first / 1024, NULL);
}

static int qualify_control_erase(u32 first, struct nw_location lanes[4])
{
    const struct k93_context_geometry geo = {3, 1985640, 976, 1, 2048, 0x63};
    struct k93_context_header old;
    u32 block = first / 1024;
    int rc;
    if (first % 1024 || selected_context_token % 1024 != 1012 ||
        block == selected_context_token / 1024 ||
        block == context_word(pending->checkpoint[0] + 12) ||
        block == context_word(pending->checkpoint[0] + 24))
        return -EINVAL;
    checkpoint_scan = true;
    rc = read_token(first, observed_record, observed_record + 8192);
    checkpoint_scan = false;
    if (rc != K93_STORAGE_READ_ERASED &&
        (rc != K93_STORAGE_READ_DATA ||
         k93_context_parse(observed_record, observed_record + 8192, &geo, first, 1952 * 1024, &old) ||
         old.generation >= (get_unaligned_le64(context_capture + 8192) >> 16)))
        return -EIO;
    return qualify_unused_block(first, lanes);
}

static int qualify_stream_block(u32 first, const u16 controls[3], struct nw_location lanes[4])
{
    u32 block = first / 1024;
    unsigned i;
    if (block >= virtual_map.virtual_blocks || block == context_word(context_capture + 12) ||
        block == context_word(context_capture + 24) || context_capture[5 * 8208 + block] != 0xff ||
        get_unaligned_le16(context_capture + 8 * 8208 + 2 * block) ||
        get_unaligned_le16(context_capture + 9 * 8208 + 2 * block))
        return -EINVAL;
    for (i = 0; i < 3; ++i)
        if (block == controls[i])
            return -EINVAL;
    return qualify_unused_block(first, lanes);
}

static int verify_blank_suffix(u32 first, unsigned offset)
{
    unsigned long start = jiffies;
    unsigned i = offset, limit = READ_ONCE(stream_blank) ? K93_MAP_BATCH : 2;
    if (offset > 1024 || first % 1024 || first / 1024 >= virtual_map.virtual_blocks)
        return -EINVAL;
    if (!READ_ONCE(pair_read))
        limit = 1;
    while (i < 1024) {
        unsigned n = 0;
        while (n < limit && i + n < 1024) {
            struct pending_read *r = &scan_reads[n];
            struct nw_location loc;
            if (linux_destination(first + i + n, &loc))
                return -EIO;
            if (n && loc.bus == scan_reads[n-1].loc.bank % 2)
                break;
            r->loc.bank = loc.bank;
            r->loc.block = loc.block;
            r->page = loc.page;
            r->main = scan_rows[n];
            r->meta = scan_rows[n] + 8192;
            ++n;
        }
        if (n > 1) {
            bool previous = checkpoint_scan;
            int rc;
            checkpoint_scan = true;
            rc = read_physical_run(scan_reads, n, K93_STORAGE_READ_ERASED);
            checkpoint_scan = previous;
            if (rc)
                return rc;
            paired_blank_pages += n;
        } else if (read_blank(first + i)) {
            return -EIO;
        }
        i += n;
        cond_resched();
    }
    ++verified_blank_blocks;
    verify_blank_ms += jiffies_to_msecs(jiffies - start);
    return 0;
}

static int verify_blank_block(u32 first, const struct nw_location lanes[4])
{
    int rc = verify_blank_suffix(first, 0);
    if (!rc)
        for (unsigned i = 0; i < 4; ++i)
            remember_erased_lane(&lanes[i]);
    return rc;
}

static int erase_verified_block(u32 first, const struct nw_location lanes[4])
{
    unsigned i;
    int rc;
    if (audit_before_block_erase(first / 1024))
        return -EIO;
    forget_stream_prefix(first);
    forget_index_block(first / 1024);
    memset(blank_pages.slots, 0, sizeof(blank_pages.slots));
    for (i = 0; i < 4; ++i)
        lane_slot(&lanes[i])->key = 0;
    for (i = 0; i < 4; ++i) {
        rc = k93_linux_erase(&lanes[i]);
        if (rc) {
            pr_err("k93-linux-nand: erase failed on block %u lane %u bank %u block %u: %d\n",
                   first / 1024, i, lanes[i].bank, lanes[i].block, rc);
            return rc;
        }
    }
    return verify_blank_block(first, lanes);
}

/* Qualification runs against the old checkpoint, before the dirty marker.
 * Retain the resolved lanes until the corresponding ordered VFL erase. */
struct stream_destination {
    u32 first;
    struct nw_location lanes[4];
    bool erase;
};

#include "../k93_block_alloc.h"

static bool precheck_stream;
static unsigned stream_precheck_reads, stream_precheck_reused;
module_param(precheck_stream, bool, 0444);
module_param(stream_precheck_reads, uint, 0444);
module_param(stream_precheck_reused, uint, 0444);

/* Read one 32-page prefix extension before a foreground publication. A
 * changed allocator choice discards the old prefix. Reads use the serial
 * checked-blank path, including its independent nonblank confirmation. */
static int precheck_next_stream(const u16 controls[3])
{
    u32 data = get_unaligned_le16(context_capture + 0x6e);
    u32 index = get_unaligned_le16(context_capture + 0x70);
    bool data_soon = data >= 896 && context_word(context_capture + 36) >= 2;
    bool index_soon = index >= 896 && context_word(context_capture + 40) >= 2;
    u32 previous = 1952;
    unsigned budget = 32;

    if (!precheck_stream || !cache_erase_refs || data >= 1023 || index >= 1023 ||
        selected_context_token % 1024 == 1012 || (!data_soon && !index_soon))
        return 0;
    for (unsigned i = 0; i < (data_soon && index_soon ? 2u : 1u); ++i) {
        struct stream_blank_prefix *p = &stream_prefix[i];
        struct nw_location lanes[4];
        u32 block;
        if (k93_select_free_except(context_capture, sizeof(context_capture), previous, &block))
            break;
        previous = block;
        /* If the first candidate was allocated, the second can move up
         * in rank without losing its independent blank observations. */
        if (!i && stream_prefix[1].key == block + 1) {
            struct stream_blank_prefix other = stream_prefix[1];
            stream_prefix[1] = *p;
            *p = other;
        }
        if (p->key != block + 1) {
            *p = (struct stream_blank_prefix){ .key = block + 1 };
            if (qualify_stream_block(block * 1024, controls, lanes)) {
                p->rejected = true;
                if (failed)
                    return -EIO;
            } else if (entire_lane_blank(&lanes[0]) && entire_lane_blank(&lanes[1]) &&
                       entire_lane_blank(&lanes[2]) && entire_lane_blank(&lanes[3])) {
                p->pages = 1024;
            }
        }
        while (!p->rejected && p->pages < 1024 && budget) {
            --budget;
            if (read_blank(block * 1024 + p->pages)) {
                p->pages = 0;
                p->rejected = true;
                if (failed)
                    return -EIO;
            } else {
                ++p->pages;
                ++stream_precheck_reads;
            }
        }
        if (!budget)
            break;
    }
    return 0;
}

static int check_blank_stream(const struct stream_destination *dst)
{
    unsigned i;
    for (i = 0; i < 2; ++i) {
        struct stream_blank_prefix p = stream_prefix[i];
        if (p.key != dst->first / 1024 + 1)
            continue;
        forget_stream_prefix(dst->first);
        if (p.rejected)
            return verify_blank_block(dst->first, dst->lanes);
        if (p.pages) {
            /* This proof admits a stream, never an individual program.
             * Re-read the first append destination now and leave all later
             * programs to the normal page-specific checks. */
            for (unsigned j = 0; j < 4; ++j) {
                struct blank_lane *lane = lane_slot(&dst->lanes[j]);
                if (lane->key == lane_key(&dst->lanes[j]))
                    lane->key = 0;
            }
            if (read_blank(dst->first) || verify_blank_suffix(dst->first, p.pages))
                return -EIO;
            stream_precheck_reused += p.pages;
            return 0;
        }
        break;
    }
    for (i = 0; i < 4; ++i)
        if (!entire_lane_blank(&dst->lanes[i]))
            return verify_blank_block(dst->first, dst->lanes);
    ++reused_erased_blocks;
    return 0;
}

static int check_stream_actions(const u16 controls[3], struct stream_destination targets[2])
{
    unsigned i;
    /* Verify ownership for every new stream, including free blocks for which
     * the native writer emits no erase. */
    for (i = 0; i < 2; ++i) {
        u32 old = context_word(context_capture + (i ? 24 : 12));
        u32 new = context_word(pending->checkpoint[0] + (i ? 24 : 12));
        if (old != new) {
            if (new >= virtual_map.virtual_blocks ||
                qualify_stream_block(new * 1024, controls, targets[i].lanes))
                return -EINVAL;
            targets[i].first = new * 1024;
        }
    }
    for (i = 0; i < actions.count; ++i) {
        const struct k93_block_action *a = &actions.ops[i];
        bool index = a->kind == K93_ERASE_INDEX || a->kind == K93_INDEX_FOOTER ||
                     a->kind == K93_APPEND_INDEX;
        struct stream_destination *dst = &targets[index];
        u32 old = context_word(context_capture + (index ? 24 : 12));
        u32 new = context_word(pending->checkpoint[0] + (index ? 24 : 12));
        u32 block = a->token / 1024;
        switch (a->kind) {
        case K93_ERASE_DATA:
        case K93_ERASE_INDEX:
            if (dst->erase || a->token % 1024 || block != new || block == old ||
                a->token != dst->first)
                return -EINVAL;
            dst->first = a->token;
            dst->erase = true;
            continue;
        case K93_DATA_FOOTER:
        case K93_INDEX_FOOTER:
            if (block != old || a->token % 1024 != 1023)
                return -EINVAL;
            break;
        case K93_APPEND_DATA:
        case K93_APPEND_INDEX:
            if (a->token != (index ? pending->index_token : pending->data_token) ||
                (block != old && block != new) || a->token % 1024 == 1023)
                return -EINVAL;
            break;
        default:
            return -EINVAL;
        }
        if ((!dst->erase || block != dst->first / 1024) && expect_blank(a->token))
            return -EIO;
    }
    for (i = 0; i < 2; ++i)
        if (context_word(context_capture + (i ? 24 : 12)) !=
            context_word(pending->checkpoint[0] + (i ? 24 : 12)) &&
            !targets[i].erase && check_blank_stream(&targets[i]))
            return -EIO;
    return 0;
}

#include "checkpoint_four.inc"
#include "batch_order.h"
static struct k93_program_page extra_pages[K93_CACHE_PAGES-1];
struct saved_index {
    unsigned data_end;
    u8 record[K93_CHECKPOINT_RECORD_BYTES];
};
static struct saved_index earlier_indexes[K93_BATCH_INDEXES - 1];
static unsigned int batched_pages, batched_requests, shared_checkpoints;
module_param(shared_checkpoints, uint, 0444);
module_param(batched_pages, uint, 0444);
module_param(batched_requests, uint, 0444);

#include "append_data_groups.inc"

static int perform_stream_actions(const struct stream_destination targets[2])
{
    unsigned i;
    for (i = 0; i < actions.count; ++i) {
        const struct k93_block_action *a = &actions.ops[i];
        const u8 *record;
        switch (a->kind) {
        case K93_ERASE_DATA:
        case K93_ERASE_INDEX:
            if (erase_verified_block(a->token, targets[a->kind == K93_ERASE_INDEX].lanes))
                return -EIO;
            continue;
        case K93_APPEND_DATA: record = staged_data_record(0); break;
        case K93_APPEND_INDEX: record = pending->index; break;
        case K93_DATA_FOOTER: record = actions.data_footer; break;
        case K93_INDEX_FOOTER: record = actions.index_footer; break;
        default: return -EINVAL;
        }
        if (append_record(a->token, record))
            return -EIO;
    }
    return 0;
}

#include "append_blank.inc"

static int publish_checkpoint_records(const struct control_publication *publication, bool pair_body,
                                      bool append_only)
{
    if (publication->rotate &&
        erase_verified_block(pending->checkpoint_token, publication->lanes))
        return -EIO;
    /* The header opens the candidate. The final record must wait for
     * independent physical verification of every preceding record. */
    if (write_checkpoint_records(pending->checkpoint_token, pending->checkpoint, pair_body))
        return -EIO;
    if (publication->rotate) {
        ++control_rollovers;
        pr_info("k93-linux-nand: verified control rollover %u -> %u, checkpoint %u -> %u, erased and read back 1024 pages\n",
                selected_context_token / 1024, pending->checkpoint_token / 1024,
                selected_context_token, pending->checkpoint_token);
    }
    selected_context_token = pending->checkpoint_token;
    memcpy(context_capture, pending->checkpoint, sizeof(context_capture));
    memcpy(directory, pending->checkpoint[4], sizeof(directory));
    memcpy(directory_meta, pending->checkpoint[4] + 8192, sizeof(directory_meta));
    cached_data = cached_index = U32_MAX;
    advance_volume_indexes(append_only && !publication->rotate);
    return 0;
}

/* GC and dirty recovery preserve their existing publication order. */
static int publish_checkpoint(const struct control_publication *publication)
{
    return publish_checkpoint_records(publication, false, false);
}

#include "linux_index_gc.inc"
#include "linux_data_gc.inc"

/* A collection in progress owns the checkpoint sequence. */
static bool frontier_admits(void)
{
    return index_audit.phase == AUDIT_IDLE && !moved_data.victim_key && !moved_data.wait;
}
static void frontier_seal_timer(struct work_struct *work);
static DECLARE_DELAYED_WORK(frontier_seal_work, frontier_seal_timer);

/* Compare scan modes against the same published checkpoint without a write. */
static int map_audit_get(char *buf, const struct kernel_param *kp)
{
    u8 digest[32];
    u64 start;
    int rc;
    mutex_lock(&lock);
    if (!context_ready || !directory_ready || recovery_ready || failed) {
        rc = -ENODATA;
    } else {
        start = ktime_get_ns();
        rc = scan_live_indexes(U32_MAX, digest);
        if (!rc)
            rc = scnprintf(buf, PAGE_SIZE, "checkpoint=%u map_sha256=%*phN elapsed_us=%llu\n",
                           selected_context_token, 32, digest, div_u64(ktime_get_ns() - start, 1000));
    }
    mutex_unlock(&lock);
    return rc;
}
static const struct kernel_param_ops map_audit_ops = { .get = map_audit_get };
module_param_cb(map_audit, &map_audit_ops, NULL, 0400);

static int load_source_index(u32 token, u32 lpn)
{
    if (token == U32_MAX) {
        memset(source_index, 0xff, sizeof(source_index));
        return 0;
    }
    if (copy_cached_source_index(token, lpn, source_index))
        return 0;
    return read_token(token, source_index, source_index + 8192);
}

static bool slice_index_gc;
module_param(slice_index_gc, bool, 0444);
static u32 index_move_steps, index_step_pages;
module_param(index_move_steps, uint, 0444);
module_param(index_step_pages, uint, 0444);
static bool pack_indexes = true;
static unsigned index_packs;
module_param(pack_indexes, bool, 0644);
module_param(index_packs, uint, 0444);

#include "index_release_steps.inc"
#include "index_pack.inc"

#include "index_tail_recovery.inc"
#include "frontier.inc"

static int publish_checked_pages(const struct k93_cached_page *pages, unsigned wanted, unsigned *written,
                                 const u16 controls[3], unsigned foreground_indexes, u32 rejected)
{
    struct control_publication publication;
    struct stream_destination targets[2] = {};
    u32 old_data, old_index;
    struct tail_recovery audit;
    /* The volume mutex protects staging for the entire write-cache drain. */
    static u32 lpns[K93_CACHE_PAGES];
    static u8 order[K93_CACHE_PAGES];
    u32 lpn, index_token, i, count = 1, groups = 1;
    bool stream = READ_ONCE(stream_blank) && READ_ONCE(pair_read);
    bool plain, defer;
    int rc;
    if (k93_lwvm_system_lpn(&volume_partition, pages[0].relative, &lpn))
        return -EIO;
    old_data = context_word(context_capture + 12);
    old_index = context_word(context_capture + 24);
    index_token = context_word(directory + 4 * (lpn / 2048));
    if (load_source_index(index_token, lpn))
        return -EIO;
    if (rejected != U32_MAX) {
        rc = k93_prepare_index_tail_update(&virtual_map, context_capture, sizeof(context_capture),
                 selected_context_token, lpn, index_token, source_index, sizeof(source_index),
                 pages[0].data, 8192, pending, controls, &actions, rejected);
        if (rc || (index_token != U32_MAX && verify_record(index_token, source_index)) ||
            qualify_index_tail(rejected, controls, &audit))
            return -EIO;
    } else {
        rc = k93_prepare_volume_update(&virtual_map, context_capture, sizeof(context_capture),
                 selected_context_token, lpn, index_token, source_index, sizeof(source_index),
                 pages[0].data, 8192, pending, controls, &actions);
    }
    if (rc && frontier.open)
        return -EAGAIN;
    if (rc) {
        pr_err_ratelimited("k93-linux-nand: no supported clean append at LPN %u checkpoint %u index %u\n",
                           lpn, selected_context_token, index_token);
        return -ENOSPC;
    }
    /* The closure requires three distinct blocks and room for a clean tail. */
    if (pending->index_token / 1024 == pending->data_token / 1024 ||
        pending->index_token / 1024 == selected_context_token / 1024 ||
        pending->data_token / 1024 == selected_context_token / 1024)
        return -EIO;
    if (actions.count > ARRAY_SIZE(actions.ops))
        return -EINVAL;
    capture_index_rejection = recover_index_tail && rejected == U32_MAX &&
                              index_audit.phase == AUDIT_IDLE && actions.count == 2 &&
                              actions.ops[0].kind == K93_APPEND_DATA && actions.ops[1].kind == K93_APPEND_INDEX;
    rc = check_stream_actions(controls, targets);
    if (rc)
        return rc;
    /* Fall back to an individual publication across allocator transitions. */
    wanted = min_t(unsigned, wanted, K93_CACHE_PAGES);
    wanted = min_t(unsigned, wanted, data_batch_slots(pending->data_token % 1024,
                   context_word(context_capture + 36), READ_ONCE(defer_data_gc)));
    if (wanted > 1 && actions.count == 2 && actions.ops[0].kind == K93_APPEND_DATA &&
        actions.ops[1].kind == K93_APPEND_INDEX) {
        unsigned capacity = min_t(unsigned, foreground_indexes, 1023 - pending->index_token % 1024);
        lpns[0] = lpn;
        for (i = 1; i < wanted; ++i)
            if (k93_lwvm_system_lpn(&volume_partition, pages[i].relative, &lpns[i]))
                return -EIO;
        wanted = plan_index_groups(lpns, wanted, capacity, order);
    } else {
        wanted = 1;
    }
    while (count < wanted) {
        unsigned page = order[count];
        u32 next_lpn = lpns[page];
        if (next_lpn / 2048 == lpn / 2048) {
            rc = k93_extend_volume_update(&virtual_map, pending, next_lpn,
                                          pages[page].data, &extra_pages[count - 1]);
        } else {
            u32 window = next_lpn / 2048;
            u32 dest = pending->index_token + groups;
            u32 src = context_word(directory + 4 * window);
            if (groups == K93_BATCH_INDEXES || pending->index_token % 1024 + groups >= 1023 ||
                src != context_word(pending->checkpoint[4] + 4 * window) ||
                load_source_index(src, next_lpn) || expect_blank(dest))
                return -EIO;
            earlier_indexes[groups - 1].data_end = count;
            memcpy(earlier_indexes[groups - 1].record, pending->index, sizeof(pending->index));
            rc = k93_batch_next_index(&virtual_map, pending, next_lpn, src, source_index,
                                      pending->data_token + count, dest, pages[page].data,
                                      &extra_pages[count - 1]);
            ++groups;
        }
        if (rc || (!stream && expect_blank(pending->data_token + count)))
            return -EIO;
        lpn = next_lpn;
        count++;
    }
    /* The first data and index destinations were checked with the stream
     * actions. Finish checking the encoded extension before its dirty marker. */
    if (stream && count > 1 && expect_blank_range(pending->data_token + 1, count - 1, K93_MAP_BATCH))
        return -EIO;
    capture_index_rejection = false;
    plain = rejected == U32_MAX && actions.count == 2 && actions.ops[0].kind == K93_APPEND_DATA &&
            actions.ops[1].kind == K93_APPEND_INDEX && frontier_admits();
    if (frontier.open) {
        /* Nothing has been programmed. The caller seals and starts again. */
        if (!plain || pending->checkpoint_token != selected_context_token + 11)
            return -EAGAIN;
        publication.rotate = false;
        rc = 0;
    } else {
        rc = preflight_checkpoint(&publication);
        if (rc)
            return rc;
        rc = append_record(pending->marker_token, pending->marker);
    }
    defer = READ_ONCE(defer_checkpoint) && plain && !publication.rotate;
    if (!rc)
        rc = count > 1 ? append_page_groups(count, groups) : perform_stream_actions(targets);
    if (!rc && rejected != U32_MAX) {
        u8 after[32];
        if (hash_index_prefix(&audit, after) || memcmp(after, audit.hash, sizeof(after)))
            rc = -EIO;
    }
    if (!rc && defer)
        frontier_advance();
    else if (!rc)
        rc = publish_checkpoint_records(&publication, !publication.rotate && READ_ONCE(pair_checkpoint),
                                       actions.count == 2 && actions.ops[0].kind == K93_APPEND_DATA &&
                                       actions.ops[1].kind == K93_APPEND_INDEX);
    if (!rc && rejected != U32_MAX) {
        rc = gc_reopen_checkpoint();
        if (!rc && (verify_record(audit.block * 1024 + 1023, actions.index_footer) ||
                    verify_record(pending->index_token, pending->index) ||
                    verify_record(pending->data_token, staged_data_record(0))))
            rc = -EIO;
        if (!rc) {
            ++index_tail_recoveries;
            pr_info("k93-linux-nand: closed rejected index tail token=%u successor=%u checkpoint=%u\n",
                    rejected, pending->index_token / 1024, selected_context_token);
        }
    }
    if (rc) {
        failed = true;
        pr_err("k93-linux-nand: publication stopped at LPN %u; writes disabled\n", lpn);
        return rc;
    }
    for (i = 0; i < groups; ++i)
        cache_published_index(pending->index_token + i,
                              i + 1 == groups ? pending->index : earlier_indexes[i].record);
    if (old_data != context_word(pending->checkpoint[0] + 12)) {
        ++data_rollovers;
        pr_info("k93-linux-nand: verified data rollover %u -> %u checkpoint %u\n",
                old_data, context_word(pending->checkpoint[0] + 12),
                pending->checkpoint_token);
    }
    if (old_index != context_word(pending->checkpoint[0] + 24)) {
        ++index_rollovers;
        pr_info("k93-linux-nand: verified index rollover %u -> %u checkpoint %u\n",
                old_index, context_word(pending->checkpoint[0] + 24),
                pending->checkpoint_token);
    }
    ++commits;
    if (groups > 1)
        ++shared_checkpoints;
    *written = count;
    if (count > 1) {
        batched_requests++;
        batched_pages += count;
    }
    return 0;
}

#include "index_tail_retry.inc"

static int linux_commit_pages(const struct k93_cached_page *pages, unsigned wanted, unsigned *written)
{
    u16 controls[3];
    unsigned foreground_indexes;
    u32 lpn, previous_steps = index_move_steps + index_audit_steps;
    int rc;
    if (failed || !context_ready || recovery_ready || !volume_partition.valid ||
        k93_lwvm_system_lpn(&volume_partition, pages[0].relative, &lpn))
        return -EIO;
    for (unsigned i = 0; i < ARRAY_SIZE(controls); ++i)
        controls[i] = get_unaligned_le16(vfl_snapshot + 0x54 + 2 * i);
    memset(blank_pages.slots, 0, sizeof(blank_pages.slots));
    blank_pages.active = true;
    if (frontier.open && frontier_commits < READ_ONCE(frontier_limit)) {
        /* Maintenance publishes its own checkpoints and waits for a seal. */
        rc = publish_with_index_retry(pages, wanted, written, controls, K93_BATCH_INDEXES);
        if (rc != -EAGAIN)
            goto done;
    }
    rc = seal_frontier();
    if (!rc)
        rc = maintain_indexes(controls, &foreground_indexes);
    if (!rc && (previous_steps == index_move_steps + index_audit_steps ||
        !data_gc_can_yield(controls, get_unaligned_le16(context_capture + 0x70), foreground_indexes)))
        rc = maybe_reclaim_data(controls);
    if (!rc)
        rc = precheck_next_stream(controls);
    if (!rc)
        rc = publish_with_index_retry(pages, wanted, written, controls, foreground_indexes);
done:
    blank_pages.active = false;
    if (frontier.open)
        mod_delayed_work(system_wq, &frontier_seal_work, msecs_to_jiffies(READ_ONCE(frontier_idle_ms)));
    return rc;
}

#include "write_cache.inc"

static void frontier_seal_timer(struct work_struct *work)
{
    mutex_lock(&lock);
    seal_frontier();
    mutex_unlock(&lock);
}

static int write_cache_status_get(char *buf, const struct kernel_param *kp)
{
    int length;
    mutex_lock(&lock);
    length = scnprintf(buf, PAGE_SIZE,
        "error=%d dirty_pages=%u first_pending_page=%d checkpoint=%u\n",
        cache_error ? cache_error : (failed ? -EIO : 0), dirty_pages,
        dirty_pages ? (int)write_pages[0].relative : -1, selected_context_token);
    mutex_unlock(&lock);
    return length;
}

static const struct kernel_param_ops write_cache_status_ops = { .get = write_cache_status_get };
module_param_cb(write_cache_status, &write_cache_status_ops, NULL, 0444);
