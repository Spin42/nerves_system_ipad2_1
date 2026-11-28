/* SPDX-License-Identifier: GPL-2.0-only */
/* One index covers 16 MiB. The 1 GiB disk has 64 such windows. Cache
 * entries belong to the volume mutex. A plain append may retain windows
 * whose published mapping has not changed. */
#define K93_VOLUME_INDEX_SLOTS 64
struct k93_volume_index {
    u8 main[8192], meta[16];
};
static struct k93_volume_index *volume_indexes;
static u32 index_keys[K93_VOLUME_INDEX_SLOTS];
static bool cache_indexes = true;
module_param(cache_indexes, bool, 0444);
static unsigned volume_index_hits, volume_index_reads, write_source_hits;
module_param(volume_index_hits, uint, 0444);
module_param(volume_index_reads, uint, 0444);
module_param(write_source_hits, uint, 0444);

static void invalidate_volume_indexes(void)
{
    memset(index_keys, 0, sizeof(index_keys));
}

static void advance_volume_indexes(bool append_only)
{
    unsigned i;
    if (!append_only || !volume_indexes) {
        invalidate_volume_indexes();
        return;
    }
    /* Both destinations were blank and no block was erased in this
     * publication. A surviving directory token still names the same page. */
    for (i = 0; i < K93_VOLUME_INDEX_SLOTS; ++i) {
        u32 base, index;
        if (!index_keys[i])
            continue;
        base = context_word(volume_indexes[i].meta + 12);
        if (k93_index_token(directory, directory_meta, base, &index) || index_keys[i] != index + 1)
            index_keys[i] = 0;
    }
}

static int volume_data_token(u32 index, u32 lpn, u32 *token)
{
    unsigned slot = (lpn / 2048) % K93_VOLUME_INDEX_SLOTS;
    struct k93_volume_index *entry = &volume_indexes[slot];
    bool hit = index_keys[slot] == index + 1;
    int mapped;
    if (index >= K93_VIRTUAL_PAGES || lpn >= 976u * 2048)
        return -EIO;
    if (!hit) {
        index_keys[slot] = 0;
        ++volume_index_reads;
        if (read_token(index, entry->main, entry->meta))
            return -EIO;
    }
    /* Check the LPN window and page type on hits as well. An unmapped
     * data page is a valid index lookup and may be cached. */
    mapped = k93_data_token(entry->main, entry->meta, lpn, token);
    if (mapped != 0 && mapped != K93_MAP_UNMAPPED) {
        index_keys[slot] = 0;
        return mapped;
    }
    if (hit)
        ++volume_index_hits;
    index_keys[slot] = index + 1;
    return mapped;
}

/* Called only after physical verification of every index and successful
 * checkpoint publication. Rotation and collection invalidate the same cache. */
static void cache_published_index(u32 index, const u8 *record)
{
    u32 base, current_index, slot;
    if (!volume_indexes || record[8192] != 0x1e)
        return;
    base = context_word(record + 8204);
    if (base % 2048 || k93_index_token(directory, directory_meta, base, &current_index) ||
        current_index != index)
        return;
    slot = (base / 2048) % K93_VOLUME_INDEX_SLOTS;
    memcpy(&volume_indexes[slot], record, sizeof(*volume_indexes));
    index_keys[slot] = index + 1;
}

/* The caller has read index from the current directory under the volume
 * mutex. The encoder receives its own copy and validates it as usual. */
static bool copy_cached_source_index(u32 index, u32 lpn, u8 *out)
{
    unsigned slot = (lpn / 2048) % K93_VOLUME_INDEX_SLOTS;
    u32 unused;
    int rc;
    if (!volume_indexes || index >= K93_VIRTUAL_PAGES || index_keys[slot] != index + 1)
        return false;
    rc = k93_data_token(volume_indexes[slot].main, volume_indexes[slot].meta, lpn, &unused);
    if (rc != 0 && rc != K93_MAP_UNMAPPED)
        return false;
    memcpy(out, &volume_indexes[slot], sizeof(*volume_indexes));
    ++write_source_hits;
    return true;
}
