/* SPDX-License-Identifier: GPL-2.0-only */
/* A window's physical index is immutable until its block is erased. Track
 * exactly which virtual blocks its 2048 entries reference, including the
 * padded last window. The volume mutex serializes reads, programs and erase.
 * A token match is sufficient only within this module's VFL mapping and
 * erase lifetime. Every physical erase invalidates affected keys first. */
struct index_references {
    u32 key;
    u32 blocks[(1952 + 31) / 32];
};
static struct index_references erase_refs[976];
static bool cache_erase_refs;
static unsigned erase_ref_reads, erase_ref_hits;
module_param(cache_erase_refs, bool, 0444);
module_param(erase_ref_reads, uint, 0444);
module_param(erase_ref_hits, uint, 0444);

static void forget_index_block(u32 block)
{
    if (!cache_erase_refs)
        return;
    for (unsigned w = 0; w < 976; ++w)
        if (erase_refs[w].key && (erase_refs[w].key - 1) / 1024 == block)
            erase_refs[w].key = 0;
}

/* U32_MAX warms the summaries before the disk is made available. Relocation
 * digests and post-erase verification retain their independent NAND reads. */
static int check_index_references(u32 excluded)
{
    if (excluded != U32_MAX && excluded >= 1952)
        return -EINVAL;
    for (unsigned w = 0; w < 976; ++w) {
        struct index_references *r = &erase_refs[w];
        u32 token = context_word(directory + 4 * w);
        if (token == U32_MAX)
            continue;
        if (token >= 1952 * 1024 || token / 1024 == excluded)
            return -EIO;
        if (r->key != token + 1) {
            r->key = 0;
            if (read_token(token, observed_record, observed_record + 8192) ||
                observed_record[8192] != 0x1e || context_word(observed_record + 8204) != w * 2048)
                return -EIO;
            memset(r->blocks, 0, sizeof(r->blocks));
            for (unsigned i = 0; i < 2048; ++i) {
                u32 data = context_word(observed_record + 4 * i);
                if (data == U32_MAX)
                    continue;
                u32 block = data / 1024;
                if (block >= 1952)
                    return -EIO;
                r->blocks[block / 32] |= 1u << (block % 32);
            }
            r->key = token + 1;
            ++erase_ref_reads;
        } else {
            ++erase_ref_hits;
        }
        if (excluded != U32_MAX && (r->blocks[excluded / 32] & (1u << (excluded % 32))))
            return -EIO;
        cond_resched();
    }
    return 0;
}
