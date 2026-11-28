/* SPDX-License-Identifier: GPL-2.0-only */
/* Explicit, load-time inspection. This mode never registers a disk. */
static u32 inspect_data_token = U32_MAX;
module_param(inspect_data_token, uint, 0400);
MODULE_PARM_DESC(inspect_data_token, "Three serial reads of an unallocated slot in the active data tail; no disk");
static u32 inspect_index_token = U32_MAX;
module_param(inspect_index_token, uint, 0400);
MODULE_PARM_DESC(inspect_index_token, "Three serial reads of an unallocated active index slot; no disk");
static char tail_report[768];
static bool tail_report_ready;

static int tail_report_get(char *buf, const struct kernel_param *kp)
{
    if (!smp_load_acquire(&tail_report_ready))
        return -ENODATA;
    return scnprintf(buf, PAGE_SIZE, "%s", tail_report);
}
static const struct kernel_param_ops tail_report_ops = { .get = tail_report_get };
module_param_cb(data_tail_report, &tail_report_ops, NULL, 0400);

module_param_cb(index_tail_report, &tail_report_ops, NULL, 0400);

static int inspect_stream_tail(u32 token, bool index)
{
    const u32 block = token / 1024, slot = token % 1024;
    u32 cursor = get_unaligned_le16(context_capture + (index ? 0x70 : 0x6e));
    struct k93_vfl_entry loc;
    u32 page;
    unsigned len, pass;
    if (!context_ready || context_recovery || block >= 1952 ||
        block != context_word(context_capture + (index ? 24 : 12)) || !cursor || slot < cursor ||
        slot >= 1023 || context_capture[5 * 8208 + block] != (index ? 0x20 : 4) ||
        context_word(context_capture + (index ? 2 : 1) * 8208 + 4 * slot) != U32_MAX ||
        k93_vfl_translate(&virtual_map, token, &loc, &page))
        return -EINVAL;
    if (index)
        for (unsigned w = 0; w < 976; ++w) {
            u32 mapped = context_word(context_capture + 4 * 8208 + 4 * w);
            if (mapped / 1024 == block && mapped % 1024 >= cursor)
                return -EINVAL;
        }
    len = scnprintf(tail_report, sizeof(tail_report),
                    "checkpoint=%u block=%u cursor=%u slot=%u bank=%u physical_block=%u page=%u\n",
                    selected_context_token, block, cursor, slot, loc.bank, loc.block, page);
    for (pass = 0; pass < 3; ++pass) {
        int rc;
        u32 bits = 0, i, first = sizeof(raw);
        u8 digest[32];
        checkpoint_scan = true;
        inspecting_blank = pass == 1 ? TAIL_READ_WORD : TAIL_READ_CONFIGURED;
        rc = read_token(token, observed_record, observed_record + 8192);
        inspecting_blank = TAIL_READ_OFF;
        checkpoint_scan = false;
        if (rc != K93_STORAGE_READ_ERASED && rc != K93_STORAGE_READ_DATA && rc != -EBADMSG)
            return -EIO;
        for (i = 0; i < sizeof(raw); ++i) {
            if (raw[i] != 0xff) {
                if (!bits)
                    first = i;
                bits += hweight8((u8)~raw[i]);
            }
        }
        sha256(raw, sizeof(raw), digest);
        len += scnprintf(tail_report + len, sizeof(tail_report) - len,
                         "pass=%u fifo=%s status=%#x result=%d zero_bits=%u first_offset=%d wire_sha256=%*phN\n",
                         pass + 1, pass == 1 ? "word" : "configured", state.status, rc,
                         bits, bits ? (int)first : -1, 32, digest);
    }
    smp_store_release(&tail_report_ready, true);
    pr_info("k93-linux-nand: inspected %s tail block %u slot %u, no disk registered\n",
            index ? "index" : "data", block, slot);
    return 0;
}
