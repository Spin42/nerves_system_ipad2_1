/* SPDX-License-Identifier: GPL-2.0-only */
/* Deferred checkpoints. A plain append leaves its verified data and index
 * rows after one dirty marker and advances the checkpoint only in RAM. The
 * ten checkpoint rows are programmed when the frontier is sealed. Cold open
 * replays an unsealed frontier from the marked predecessor, so each such
 * append is durable once its index row has been read back. The volume mutex
 * protects all of this state. */
static bool defer_checkpoint;
module_param(defer_checkpoint, bool, 0444);
MODULE_PARM_DESC(defer_checkpoint, "Leave plain appends as a replayable frontier and seal the checkpoint later");
static unsigned frontier_limit = 64, frontier_idle_ms = 200;
module_param(frontier_limit, uint, 0644);
module_param(frontier_idle_ms, uint, 0644);
static unsigned frontier_commits, deferred_commits, sealed_frontiers;
module_param(frontier_commits, uint, 0444);
module_param(deferred_commits, uint, 0444);
module_param(sealed_frontiers, uint, 0444);
static struct {
    bool open;
    u64 generation;
} frontier;

/* Every checkpoint in a frontier carries the generation its seal publishes. */
static void frontier_set_generation(u8 checkpoint[10][K93_CHECKPOINT_RECORD_BYTES], u64 generation)
{
    for (unsigned i = 0; i < 10; ++i)
        put_unaligned_le64((generation << 16) | 0x1f, checkpoint[i] + 8192);
}

static void frontier_advance(void)
{
    if (!frontier.open) {
        frontier.generation = (get_unaligned_le64(context_capture + 8192) >> 16) + 1;
        frontier.open = true;
    }
    frontier_set_generation(pending->checkpoint, frontier.generation);
    memcpy(context_capture, pending->checkpoint, sizeof(context_capture));
    memcpy(directory, pending->checkpoint[4], sizeof(directory));
    memcpy(directory_meta, pending->checkpoint[4] + 8192, sizeof(directory_meta));
    cached_data = cached_index = U32_MAX;
    advance_volume_indexes(true);
    ++frontier_commits;
    ++deferred_commits;
}

/* Publish the current RAM checkpoint directly after the dirty marker. */
static int seal_frontier(void)
{
    u32 target = selected_context_token + 11;
    if (!frontier.open)
        return 0;
    if (failed || target / 1024 != selected_context_token / 1024)
        return -EIO;
    if (write_checkpoint_records(target, (const u8 (*)[K93_CHECKPOINT_RECORD_BYTES])context_capture,
                                 READ_ONCE(pair_checkpoint))) {
        failed = true;
        pr_err("k93-linux-nand: frontier seal stopped at checkpoint %u; writes disabled\n", target);
        return -EIO;
    }
    selected_context_token = target;
    frontier.open = false;
    frontier_commits = 0;
    ++sealed_frontiers;
    return 0;
}
