// SPDX-License-Identifier: GPL-2.0-only
/* Read-only recovery fixture. Fields follow media order. All words are LE. */
static u8 *dirty_snapshot;
#include "dirty_recovery.h"
#ifndef K93_LINUX_NAND
static bool dirty_exported;
static ssize_t dirty_audit_read(struct file *file, struct kobject *obj,
        struct bin_attribute *attr, char *buffer, loff_t offset, size_t count)
{
    return memory_read_from_buffer(buffer, count, &offset, dirty_snapshot, attr->size);
}
static struct bin_attribute dirty_attribute = {
    .attr = { .name = "dirty_audit", .mode = 0400 }, .read = dirty_audit_read,
};
static void release_dirty_audit(void)
{
    if (dirty_exported)
        sysfs_remove_bin_file(&THIS_MODULE->mkobj.kobj, &dirty_attribute);
    vfree(dirty_snapshot);
    dirty_snapshot = NULL;
    dirty_exported = false;
}
#else
static void release_dirty_audit(void)
{
    vfree(dirty_snapshot);
    dirty_snapshot = NULL;
}
#endif
static int capture_dirty_audit(const u8 *cp, u32 start)
{
    const u32 windows = 976, slots = 1024, lpns = 1985640;
    u32 window, stream, slot, token, block;
    u8 *cursor;
    int rc;

    if (!recovery_ready || !context_recovery || memcmp(cp, "CX01", 4))
        return -ENODATA;
    dirty_snapshot = vmalloc(sizeof(struct dirty_image));
    if (!dirty_snapshot)
        return -ENOMEM;
    cursor = dirty_snapshot;
    put_unaligned_le32(start, cursor);
    cursor += 4;
    memcpy(cursor, cp, sizeof(context_capture));
    cursor += sizeof(context_capture);
    memcpy(cursor, recovery_heads, sizeof(recovery_heads));
    cursor += sizeof(recovery_heads);
    memcpy(cursor, recovered_map.tokens, lpns * 4);
    cursor += lpns * 4;
    checkpoint_scan = true;
    for (window = 0; window < windows; window++, cursor += 8208) {
        token = context_word(cp + 4 * 8208 + window * 4);
        memset(cursor, 0xff, 8208);
        if (token == U32_MAX)
            continue;
        rc = read_token(token, cursor, cursor + 8192);
        if (rc || cursor[8192] != 0x1e || context_word(cursor + 8204) != 2048 * window)
            return -EIO;
    }
    for (stream = 0; stream < 2; stream++) {
        block = context_word(cp + (stream ? 24 : 12));
        for (slot = 0; slot < slots; slot++, cursor += 20) {
            memset(cursor + 4, 0xff, 16);
            rc = read_token(block * slots + slot, vfl_scratch, cursor + 4);
            if (rc != K93_STORAGE_READ_DATA && rc != K93_STORAGE_READ_ERASED)
                return -EIO;
            put_unaligned_le32(rc, cursor);
        }
    }
    checkpoint_scan = false;
#ifndef K93_LINUX_NAND
    dirty_attribute.size = sizeof(struct dirty_image);
    rc = sysfs_create_bin_file(&THIS_MODULE->mkobj.kobj, &dirty_attribute);
    dirty_exported = !rc;
    return rc;
#else
    return 0;
#endif
}
#ifdef K93_LINUX_NAND
static void prepare_unchanged_checkpoint(struct k93_clean_update *update, u32 start)
{
    u64 seq = get_unaligned_le64(context_capture+16)+1;
    u64 generation = (get_unaligned_le64(context_capture+8192)>>16)+1;

    memcpy(update->checkpoint, context_capture, sizeof(context_capture));
    memcpy(update->marker, context_capture + 2*DR_RECORD, DR_RECORD);
    update->marker_token = start+10;
    update->checkpoint_token = start+11;
    put_unaligned_le64(seq, update->checkpoint[0]+16);
    put_unaligned_le64(seq, update->checkpoint[0]+28);
    for (unsigned i = 0; i < 10; ++i)
        put_unaligned_le64((generation<<16)|0x1f, update->checkpoint[i]+8192);
}
/* This recovery performs no block erase or data/index program. It is limited
 * to a matching marker and an empty suffix in the same control block. */
static int seal_unchanged_checkpoint(void)
{
    struct dirty_counts *counts;
    int rc;
    u32 i, block, start = selected_context_token;
    const u32 stride = DR_RECORD;
    const struct control_publication pub = { .rotate = false };

    if (start % 1024 > 1001) return -EROFS;
    rc = capture_dirty_audit(context_capture, start);
    if (rc) return rc;
    counts = kvzalloc(sizeof(*counts), GFP_KERNEL);
    if (!counts) return -ENOMEM;
    rc = k93_dirty_unchanged((struct dirty_image *)dirty_snapshot, counts);
    if (!rc)
        pr_info("k93-linux-nand: dirty marker audit matched %u mappings and %u indexes, preserving %u unmapped stale pages\n",
                counts->mapped, counts->windows, counts->stale);
    kvfree(counts);
    release_dirty_audit();
    if (rc) return -EROFS;

    for (i = 0; i < 3; i++) {
        block = get_unaligned_le16(vfl_snapshot + 0x54 + 2*i);
        if (block >= DR_BLOCKS || context_capture[5*stride+block] !=
                (block == start/1024 ? 0x10 : 2)) return -EROFS;
    }
    /* Every saved closed data/index block must still carry its matching
     * close record. A missing footer can represent an interrupted rollover. */
    checkpoint_scan = true;
    for (block = 0; block < DR_BLOCKS; block++) {
        u8 kind = context_capture[5*stride+block];
        if (kind != 1 && kind != 0x40) continue;
        if (read_token(block*1024+1023, observed_record, observed_record+8192) ||
            observed_record[8192] != (kind == 1 ? 0x1c : 0x1d)) return -EROFS;
        cond_resched();
    }
    checkpoint_scan = false;
    if (read_token(start+10, observed_record, observed_record+8192) ||
        memcmp(observed_record, context_capture+2*stride, stride)) return -EROFS;
    for (i = start%1024+11; i < 1024; i++)
        if (expect_blank(start/1024*1024+i)) return -EROFS;
    pending = kvzalloc(sizeof(*pending), GFP_KERNEL);
    if (!pending) return -ENOMEM;
    prepare_unchanged_checkpoint(pending, start);
    rc = publish_checkpoint(&pub);
    if (rc) return rc;
    context_recovery = false;
    rc = gc_reopen_checkpoint();
    if (rc) return rc;
    vfree(recovered_map.tokens);
    recovered_map.tokens = NULL;
    recovery_ready = false;
    cached_index = cached_data = U32_MAX;
    volume_partition.valid = false;
    pr_info("k93-linux-nand: recovered dirty checkpoint %u, reopened clean checkpoint %u without erase\n",
            start, selected_context_token);
    return 0;
}
#endif
