/* SPDX-License-Identifier: GPL-2.0-only */
/* Physical data-GC inputs tied to a particular clean CX01 checkpoint. */
static int data_victim = -1;
module_param(data_victim, int, 0400);
MODULE_PARM_DESC(data_victim, "Capture a closed data block's footer and live physical records; no disk");

static struct bin_attribute victim_attribute = {
    .attr = { .name = "data_victim_capture", .mode = 0400 },
    .read = sysfs_bin_attr_simple_read,
};

/* Determine live pages from the forward map. The reverse footer alone also
 * includes obsolete versions of pages that moved to another physical slot. */
static int collect_victim_lpns(u32 block, u32 logical, u32 *slots, u32 expected)
{
    u32 window, count = 0;

    memset(slots, 0xff, 1023 * sizeof(*slots));
    for (window = 0; window < 976; ++window) {
        u32 token = context_word(directory + 4 * window);
        u32 base = window * 2048, offset;

        if (token == U32_MAX)
            continue;
        if (base >= logical || token / 1024 == block ||
            read_token(token, index_page, index_meta) ||
            index_meta[0] != 0x1e || context_word(index_meta + 12) != base)
            return -EUCLEAN;
        for (offset = 0; offset < 2048 && base + offset < logical; ++offset) {
            u32 page = context_word(index_page + 4 * offset);
            u32 slot = page % 1024;

            if (page / 1024 != block)
                continue;
            if (slot == 1023 || slots[slot] != U32_MAX || count == expected)
                return -EUCLEAN;
            slots[slot] = base + offset;
            ++count;
        }
        cond_resched();
    }
    return count == expected ? 0 : -EUCLEAN;
}

static int capture_data_victim(void)
{
    const unsigned int record = 8208, header = 32, row = 8 + record;
    u32 block = data_victim, logical = context_word(context_capture + 8);
    u32 expected, slot, *slots, first = block * 1024;
    u8 *buf, *footer, *entry;
    size_t bytes;
    int rc;

    if (!context_ready || !directory_ready || context_recovery || recovery_ready ||
        virtual_map.virtual_blocks != 1952 || block >= 1952 || logical != 1985640 ||
        block == context_word(context_capture + 12) || block == context_word(context_capture + 24) ||
        context_capture[5 * record + block] != 1 ||
        get_unaligned_le16(context_capture + 8 * record + 2 * block))
        return -EINVAL;
    expected = get_unaligned_le16(context_capture + 9 * record + 2 * block);
    if (expected > 1023)
        return -EUCLEAN;
    slots = kmalloc_array(1023, sizeof(*slots), GFP_KERNEL);
    if (!slots)
        return -ENOMEM;
    rc = collect_victim_lpns(block, logical, slots, expected);
    if (rc)
        goto out_slots;
    bytes = header + record + expected * row;
    buf = vmalloc(bytes);
    if (!buf) {
        rc = -ENOMEM;
        goto out_slots;
    }
    memcpy(buf, "K93DATA1", 8);
    put_unaligned_le32(selected_context_token, buf + 8);
    put_unaligned_le32(block, buf + 12);
    put_unaligned_le32(expected, buf + 16);
    put_unaligned_le32(first + 1023, buf + 20);
    put_unaligned_le32(logical, buf + 24);
    put_unaligned_le32(row, buf + 28);
    footer = buf + header;
    rc = -EIO;
    if (read_token(first + 1023, footer, footer + 8192) || footer[8192] != 0x1c)
        goto out_buf;
    entry = footer + record;
    for (slot = 0; slot < 1023; ++slot) {
        u32 lpn = slots[slot];

        if (lpn == U32_MAX)
            continue;
        if (context_word(footer + 4 * slot) != lpn ||
            read_token(first + slot, entry + 8, entry + 8 + 8192) ||
            k93_data_matches(entry + 8 + 8192, lpn))
            goto out_buf;
        put_unaligned_le32(first + slot, entry);
        put_unaligned_le32(lpn, entry + 4);
        entry += row;
    }
    victim_attribute.private = buf;
    victim_attribute.size = bytes;
    rc = sysfs_create_bin_file(&THIS_MODULE->mkobj.kobj, &victim_attribute);
    if (!rc) {
        k93_info("k93-storage-ro: captured closed data block=%u live=%u checkpoint=%u; no disk\n",
                 block, expected, selected_context_token);
        goto out_slots;
    }
    victim_attribute.private = NULL;
out_buf:
    vfree(buf);
out_slots:
    kfree(slots);
    return rc;
}
