/* SPDX-License-Identifier: GPL-2.0-only */
/* Experimental until the short-footer program has passed physical readback. */
static bool recover_index_tail;
static unsigned index_tail_recoveries;
module_param(recover_index_tail, bool, 0444);
module_param(index_tail_recoveries, uint, 0444);
struct tail_recovery {
    u32 block, cursor;
    u8 hash[32];
};

/* Identify the exact wire bit through both serial receive paths. The caller
 * still excludes the entire remaining tail, including this token. */
static int confirm_index_bit(u32 token)
{
    enum tail_read_mode previous_mode = inspecting_blank;
    bool previous_scan = checkpoint_scan;
    unsigned bit = 0;
    int rc = -EIO;

    checkpoint_scan = true;
    for (unsigned pass = 0; pass < 2; ++pass) {
        unsigned offset, seen;
        inspecting_blank = pass ? TAIL_READ_WORD : TAIL_READ_CONFIGURED;
        if (read_token(token, observed_record, observed_record + 8192) != -EBADMSG)
            goto out;
        for (offset = 0; offset < sizeof(raw) && raw[offset] == 0xff; ++offset)
            ;
        if (offset == sizeof(raw) || hweight8((u8)~raw[offset]) != 1 ||
            memchr_inv(raw + offset + 1, 0xff, sizeof(raw) - offset - 1))
            goto out;
        seen = 8 * offset + __ffs((unsigned long)(u8)~raw[offset]);
        if (pass && seen != bit)
            goto out;
        bit = seen;
    }
    pr_info("k93-linux-nand: confirmed rejected index token=%u wire_offset=%u bit=%u\n",
            token, bit / 8, bit % 8);
    rc = 0;
out:
    inspecting_blank = previous_mode;
    checkpoint_scan = previous_scan;
    return rc;
}

static int hash_index_prefix(const struct tail_recovery *audit, u8 hash[32])
{
    struct sha256_state state;
    sha256_init(&state);
    for (u32 slot = 0; slot < audit->cursor; ++slot) {
        if (read_token(audit->block * 1024 + slot, observed_record, observed_record + 8192) ||
            observed_record[8192] != 0x1e ||
            context_word(observed_record + 8204) != context_word(context_capture + 2 * 8208 + 4 * slot))
            return -EIO;
        sha256_update(&state, observed_record, sizeof(observed_record));
        cond_resched();
    }
    sha256_final(&state, hash);
    return 0;
}

static int qualify_index_tail(u32 rejected, const u16 controls[3], struct tail_recovery *audit)
{
    struct nw_location lanes[4];
    u32 next = pending->index_token / 1024;
    audit->block = context_word(context_capture + 24);
    audit->cursor = get_unaligned_le16(context_capture + 0x70);
    for (unsigned i = 0; i < 10; ++i)
        if (verify_record(selected_context_token + i, context_capture + i * 8208))
            return -EIO;
    if (read_blank(selected_context_token + 10) || memcmp(directory, context_capture + 4 * 8208, 8192) ||
        rejected / 1024 != audit->block || rejected % 1024 < audit->cursor ||
        rejected % 1024 == 1023 || next == audit->block || pending->index_token % 1024 ||
        qualify_unused_lanes(audit->block * 1024, lanes) || confirm_index_bit(rejected) ||
        read_blank(audit->block * 1024 + 1023) ||
        qualify_stream_block(next * 1024, controls, lanes) || verify_blank_block(next * 1024, lanes))
        return -EIO;
    /* An index block must contain no live data payload. Check even padded
     * entries against the actual NAND records, independently of live counts. */
    for (unsigned w = 0; w < 976; ++w) {
        u32 t = context_word(directory + 4 * w);
        if (t == U32_MAX)
            continue;
        if (t >= 1952 * 1024 || t / 1024 == next || read_token(t, observed_record, observed_record + 8192) ||
            observed_record[8192] != 0x1e || context_word(observed_record + 8204) != w * 2048)
            return -EIO;
        for (unsigned i = 0; i < 2048; ++i) {
            u32 data = context_word(observed_record + 4 * i);
            if (data != U32_MAX && (data >= 1952 * 1024 || data / 1024 == audit->block ||
                                    data / 1024 == next))
                return -EIO;
        }
        cond_resched();
    }
    return hash_index_prefix(audit, audit->hash);
}
