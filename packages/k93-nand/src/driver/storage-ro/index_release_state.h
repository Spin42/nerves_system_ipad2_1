/* SPDX-License-Identifier: GPL-2.0-only */
/* RAM-only work. The native checkpoint keeps the victim allocated until
 * every surviving index record has passed its independent post-erase read. */
enum index_audit_phase { AUDIT_IDLE, AUDIT_BEFORE_ERASE, AUDIT_AFTER_ERASE };
static struct {
    enum index_audit_phase phase;
    u32 victim, wear, cursor;
    struct {
        u32 token;
        u8 hash[32];
    } row[976];
} index_audit;

static int audit_before_block_erase(u32 block)
{
    if (index_audit.phase == AUDIT_IDLE)
        return 0;
    for (unsigned w = index_audit.cursor; w < 976; ++w) {
        if (index_audit.row[w].token / 1024 != block)
            continue;
        if (index_audit.phase == AUDIT_AFTER_ERASE)
            return -EIO;
        index_audit.row[w].token = U32_MAX;
    }
    return 0;
}
