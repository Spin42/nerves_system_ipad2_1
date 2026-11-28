/* SPDX-License-Identifier: GPL-2.0-only */
/* Extra readback evidence for an evacuated, still-allocated block. The
 * on-media move checkpoint is sufficient to resume as an ordinary zero-live
 * release after a restart. This cache never authorizes an erase. */
static struct {
    u32 victim_key, first, pages, index_wear, nr_indexes, wait;
    u8 data_hash[32];
    struct {
        u32 window, token;
        u8 hash[32];
    } index[976];
} moved_data;

static int finish_data_move(const struct data_collection *gc)
{
    struct sha256_state hash;
    u8 digest[32];
    if (scan_index_map(gc->victim, digest, NULL, gc->indexes, gc->nr_indexes) ||
        memcmp(digest, gc->map_digest, sizeof(digest)) || verify_data_payloads(gc)) {
        failed = true;
        return -EIO;
    }
    moved_data.first = gc->first_data;
    moved_data.pages = gc->live;
    sha256_init(&hash);
    for (unsigned i = 0; i < gc->live; ++i)
        sha256_update(&hash, gc->records[i], sizeof(gc->records[i]));
    sha256_final(&hash, moved_data.data_hash);
    moved_data.nr_indexes = gc->nr_indexes;
    moved_data.index_wear = context_word(context_capture + 7 * 8208 + 4 * (gc->indexes[0].target / 1024));
    for (unsigned i = 0; i < gc->nr_indexes; ++i) {
        const struct gc_index_copy *idx = &gc->indexes[i];
        moved_data.index[i].window = idx->window;
        moved_data.index[i].token = idx->target;
        sha256(idx->record, sizeof(idx->record), moved_data.index[i].hash);
    }
    moved_data.victim_key = gc->victim + 1;
    /* One ext4 fsync typically makes three native publications. Leave room
     * for intervening appends, but finish sooner on the last spare. */
    moved_data.wait = 8;
    ++data_move_steps;
    pr_info("k93-linux-nand: verified data move block=%u moved=%u indexes=%u checkpoint=%u\n",
            gc->victim, gc->live, gc->nr_indexes, selected_context_token);
    return 0;
}

static int verify_moved_data(void)
{
    struct sha256_state hash;
    u8 digest[32];
    for (unsigned i = 0; i < moved_data.nr_indexes; ++i) {
        u32 token = moved_data.index[i].token;
        /* A later append can supersede a mapping window; a later index
         * collection can also erase and eventually reuse its physical token. */
        if (context_word(directory + 4 * moved_data.index[i].window) != token ||
            context_word(context_capture + 7 * 8208 + 4 * (token / 1024)) != moved_data.index_wear)
            continue;
        if (read_token(token, observed_record, observed_record + 8192))
            return -EIO;
        sha256(observed_record, sizeof(observed_record), digest);
        if (memcmp(digest, moved_data.index[i].hash, sizeof(digest)))
            return -EIO;
    }
    if (!moved_data.pages)
        return 0;
    sha256_init(&hash);
    for (unsigned i = 0; i < moved_data.pages; ++i) {
        if (read_token(moved_data.first + i, observed_record, observed_record + 8192))
            return -EIO;
        sha256_update(&hash, observed_record, sizeof(observed_record));
    }
    sha256_final(&hash, digest);
    return memcmp(digest, moved_data.data_hash, sizeof(digest)) ? -EIO : 0;
}
