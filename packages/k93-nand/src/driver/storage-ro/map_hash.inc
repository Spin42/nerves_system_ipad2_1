/* SPDX-License-Identifier: GPL-2.0-only */
/* Map scans run under the volume mutex. Only the hash worker touches the
 * digest while it is queued. All scan exits join it before returning. */
#ifdef K93_LINUX_NAND
static struct workqueue_struct *map_hash_queue;
static bool parallel_map_hash = true;
module_param(parallel_map_hash, bool, 0644);
#define K93_HASH_CHUNK (16 * 8192)
static u8 map_hash_chunks[2][K93_HASH_CHUNK];
static struct sha256_state *queued_hash;
static const u8 *queued_chunk;
static void update_map_hash_work(struct work_struct *work)
{
    sha256_update(queued_hash, queued_chunk, K93_HASH_CHUNK);
}
static DECLARE_WORK(map_hash_work, update_map_hash_work);

static void open_map_hash_queue(void)
{
    /* kblockd may synchronously wait on the digest during reclaim. */
    map_hash_queue = alloc_workqueue("k93_map_hash", WQ_UNBOUND | WQ_MEM_RECLAIM, 1);
}

static void close_map_hash_queue(void)
{
    if (map_hash_queue) {
        destroy_workqueue(map_hash_queue);
        map_hash_queue = NULL;
    }
}
#endif

struct map_hash {
    struct sha256_state state;
#ifdef K93_LINUX_NAND
    unsigned fill, slot;
    bool parallel;
#endif
};

static void map_hash_init(struct map_hash *hash)
{
    sha256_init(&hash->state);
#ifdef K93_LINUX_NAND
    hash->fill = hash->slot = 0;
    hash->parallel = map_hash_queue && READ_ONCE(parallel_map_hash) && num_online_cpus() > 1;
#endif
}

static void map_hash_update(struct map_hash *hash, const u8 *src, unsigned bytes)
{
#ifdef K93_LINUX_NAND
    if (hash->parallel) {
        while (bytes) {
            unsigned part = min_t(unsigned, bytes, K93_HASH_CHUNK - hash->fill);
            memcpy(map_hash_chunks[hash->slot] + hash->fill, src, part);
            hash->fill += part;
            bytes -= part;
            src += part;
            if (hash->fill == K93_HASH_CHUNK) {
                flush_work(&map_hash_work);
                queued_hash = &hash->state;
                queued_chunk = map_hash_chunks[hash->slot];
                queue_work(map_hash_queue, &map_hash_work);
                hash->slot ^= 1;
                hash->fill = 0;
            }
        }
        return;
    }
#endif
    sha256_update(&hash->state, src, bytes);
}

static void map_hash_finish(struct map_hash *hash, u8 *digest)
{
#ifdef K93_LINUX_NAND
    if (hash->parallel) {
        flush_work(&map_hash_work);
        queued_hash = NULL;
        queued_chunk = NULL;
        if (digest && hash->fill)
            sha256_update(&hash->state, map_hash_chunks[hash->slot], hash->fill);
    }
#endif
    if (digest)
        sha256_final(&hash->state, digest);
}
