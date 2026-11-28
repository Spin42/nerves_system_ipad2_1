/* SPDX-License-Identifier: GPL-2.0-only */
/* Verify native directory -> index -> payload ownership. Closed blocks supply
 * immutable reverse tables. Open blocks supply them in the checkpoint itself.
 * Never use a scan's newest uncommitted data version to replace an older
 * checkpoint mapping. All temporary storage is released before disk setup. */
static int verify_checkpoint_map(const u8 *cp, u32 start)
{
    const unsigned blocks = 1952, slots = 1024, stride = 8208;
    const u8 *classes = cp + 5 * stride;
    u32 data = context_word(cp + 12), index = context_word(cp + 24);
    u32 dc = get_unaligned_le16(cp + 0x6e), ic = get_unaligned_le16(cp + 0x70);
    u32 ndata = 0, nindex = 0, free_blocks = 0, controls = 0, mapped = 0, windows = 0;
    u32 *reverse;
    u16 *live;
    int rc = -EUCLEAN;

    if (data >= blocks || index >= blocks || dc > 1023 || ic > 1023 || classes[data] != 4 ||
        classes[index] != 0x20 || start / slots >= blocks || classes[start / slots] != 0x10 ||
        context_word(cp + 0x34) != 10)
        return -EUCLEAN;
    /* Native count pages reuse the tail of the serialized wear buffer.
     * In particular this detects a readable, partly erased final record. */
    for (unsigned i = 0; i < 10; ++i)
        if (memcmp(cp + i * stride + 8192, cp + 8192, 16))
            return -EUCLEAN;
    for (unsigned i = 8; i <= 9; ++i)
        if (memcmp(cp + i * stride + 2 * blocks, cp + 7 * stride + 2 * blocks, 8192 - 2 * blocks))
            return -EUCLEAN;
    for (unsigned i = 0; i < 3; ++i) {
        u32 b = get_unaligned_le16(vfl_snapshot + 0x54 + 2 * i);
        if (b >= blocks || classes[b] != (b == start / slots ? 0x10 : 2))
            return -EUCLEAN;
    }
    reverse = kvmalloc_array(blocks * slots, sizeof(*reverse), GFP_KERNEL);
    live = kcalloc(blocks, sizeof(*live), GFP_KERNEL);
    if (!reverse || !live) {
        rc = -ENOMEM;
        goto out;
    }
    for (u32 b = 0; b < blocks; ++b) {
        const u8 *table;
        u32 used_data = get_unaligned_le16(cp + 9 * stride + 2 * b);
        u32 used_index = get_unaligned_le16(cp + 8 * stride + 2 * b);
        unsigned type = classes[b];
        bool is_index = type == 0x20 || type == 0x40;
        bool is_data = type == 1 || type == 4;
        if ((!is_index && used_index) || (!is_data && used_data) || used_index > 1023 || used_data > 1023)
            goto out;
        if (is_index)
            ++nindex;
        else if (is_data)
            ++ndata;
        else if (type == 0xff) {
            ++free_blocks;
            continue;
        } else if (type == 0x10 || type == 2) {
            ++controls;
            continue;
        } else
            goto out;
        if (type == 4 || type == 0x20) {
            if (b != (is_index ? index : data))
                goto out;
            table = cp + (is_index ? 2 : 1) * stride;
            unsigned end = is_index ? ic : dc;
            for (unsigned j = 0; j < 2048; ++j) {
                u32 lpn = context_word(table + 4 * j);
                if (j < end ? (lpn >= 1985640 || (is_index && lpn % 2048)) : lpn != U32_MAX)
                    goto out;
            }
        } else {
            /* A zero-live victim may already have been erased under its
             * last clean checkpoint. No reference to it is admissible. */
            if (!used_data && !used_index)
                continue;
            int status = read_token(b * slots + 1023, observed_record, observed_record + 8192);
            if (status) {
                rc = status == K93_STORAGE_READ_ERASED ? -EUCLEAN : -EIO;
                goto out;
            }
            if (observed_record[8192] != (is_index ? 0x1d : 0x1c))
                goto out;
            table = observed_record;
        }
        for (unsigned j = 0; j < 1023; ++j)
            reverse[b * slots + j] = context_word(table + j * 4);
        cond_resched();
    }
    if (ndata != context_word(cp + 44) || nindex != context_word(cp + 48) || controls != 3 ||
        free_blocks != get_unaligned_le64(cp + 3 * stride + 0x50) || context_word(cp + 36) > free_blocks ||
        free_blocks - context_word(cp + 36) != context_word(cp + 40))
        goto out;
    for (u32 w = 0; w < 976; ++w) {
        u32 t = context_word(cp + 4 * stride + 4 * w), b = t / slots;
        if (t == U32_MAX)
            continue;
        if (w * 2048 >= 1985640 || b >= blocks || t % slots >= (b == index ? ic : 1023) ||
            (b != index && classes[b] != 0x40) || !get_unaligned_le16(cp + 8 * stride + 2 * b) ||
            reverse[t] != w * 2048)
            goto out;
        ++live[b];
        ++windows;
        int status = read_token(t, observed_record, observed_record + 8192);
        if (status) {
            rc = status == K93_STORAGE_READ_ERASED ? -EUCLEAN : -EIO;
            goto out;
        }
        if (observed_record[8192] != 0x1e || context_word(observed_record + 8204) != w * 2048)
            goto out;
        for (u32 j = 0; j < 2048; ++j) {
            u32 lpn = w * 2048 + j;
            t = context_word(observed_record + 4 * j);
            if (t == U32_MAX)
                continue;
            b = t / slots;
            if (lpn >= 1985640 || b >= blocks || t % slots >= (b == data ? dc : 1023) ||
                (b != data && classes[b] != 1) || !get_unaligned_le16(cp + 9 * stride + 2 * b) ||
                reverse[t] != lpn)
                goto out;
            if (b == data) {
                /* Open streams have no physical footer yet. Check the
                 * selected row against its own tag before admitting writes. */
                status = read_token(t, vfl_scratch, vfl_scratch_meta);
                if (status) {
                    rc = status == K93_STORAGE_READ_ERASED ? -EUCLEAN : -EIO;
                    goto out;
                }
                if (k93_data_matches(vfl_scratch_meta, lpn))
                    goto out;
            }
            ++live[b];
            ++mapped;
        }
        cond_resched();
    }
    for (u32 b = 0; b < blocks; ++b)
        if (live[b] !=
            get_unaligned_le16(cp + 8 * stride + 2 * b) + get_unaligned_le16(cp + 9 * stride + 2 * b))
            goto out;
    /* The directory, every index and every per-block count agree at this
     * point. The window total is a carried statistic: iOS publishes clean
     * checkpoints in which it lags the directory, so it is reported only. */
    if (mapped == get_unaligned_le64(cp + 3 * stride + 0x40)) {
        if (windows != get_unaligned_le64(cp + 3 * stride + 0x48))
            pr_info("k93-linux-nand: checkpoint %u records %llu index windows, directory holds %u\n",
                    start, get_unaligned_le64(cp + 3 * stride + 0x48), windows);
        rc = 0;
    }
out:
    kvfree(reverse);
    kfree(live);
    return rc;
}
