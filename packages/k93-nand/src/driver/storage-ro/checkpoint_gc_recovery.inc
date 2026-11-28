/* SPDX-License-Identifier: GPL-2.0-only */
/* Reconstruct a move from the old physical sources, or a release from a
 * zero-live, fully erased victim. The shared publication path compares every
 * surviving control row and independently audits the prospective mapping. */
static int reconstruct_collection(struct k93_clean_update *update, u32 target)
{
    const u8 *old = context_capture;
    u16 ring[3];
    u32 data_block = context_word(old + 12), index_block = context_word(old + 24);
    u32 d0 = get_unaligned_le16(old + 0x6e), i0 = get_unaligned_le16(old + 0x70);
    u32 d1, i1, victim, live, want_free, old_free, moves_done = 0;
    struct k93_data_move *moves = NULL;
    bool data, release;
    int rc;

    if (read_token(target, observed_record, observed_record + 8192))
        return -EIO;
    d1 = get_unaligned_le16(observed_record + 0x6e);
    i1 = get_unaligned_le16(observed_record + 0x70);
    if (context_word(observed_record + 12) != data_block ||
        context_word(observed_record + 24) != index_block || d1 < d0 || i1 < i0 || i1 > 1023 || d1 > 1023)
        return -EROFS;
    release = d1 == d0 && i1 == i0;
    data = release ? context_word(observed_record + 36) > context_word(old + 36) : d1 > d0;
    want_free = context_word(observed_record + (data ? 36 : 40));
    old_free = context_word(old + (data ? 36 : 40));
    if (release ? want_free != old_free + 1 : want_free != old_free || i1 == i0)
        return -EROFS;
    for (unsigned i = 0; i < 3; ++i)
        ring[i] = get_unaligned_le16(vfl_snapshot + 0x54 + 2 * i);
    rc = data ? k93_data_gc_select(old, sizeof(context_capture), ring, &victim, &live)
              : k93_gc_select(old, sizeof(context_capture), ring, &victim, &live);
    if (rc || (release && live))
        return -EROFS;
    rc = data ? k93_data_gc_begin(old, sizeof(context_capture), selected_context_token, ring, victim, update)
              : k93_gc_begin(old, sizeof(context_capture), selected_context_token, ring, victim, update);
    if (rc || update->checkpoint_token != target)
        return -EROFS;
    if (release) {
        for (unsigned i = 0; i < 1024; ++i) {
            rc = read_token(victim * 1024 + i, observed_record, observed_record + 8192);
            if (rc != K93_STORAGE_READ_ERASED)
                return rc == K93_STORAGE_READ_DATA ? -EROFS : -EIO;
        }
        rc = data ? k93_data_gc_release(update, victim) : k93_gc_release(update, victim);
        return rc ? -EROFS : 0;
    }
    if (data) {
        if (live != d1 - d0)
            return -EROFS;
        moves = kvmalloc_array(live, sizeof(*moves), GFP_KERNEL);
        if (!moves)
            return -ENOMEM;
    } else if (i1 - i0 > live) {
        return -EROFS;
    }
    for (unsigned i = d0; i < d1; ++i) {
        u32 token = data_block * 1024 + i, lpn, index, source;
        rc = read_token(token, observed_record, observed_record + 8192);
        if (rc) {
            rc = rc == K93_STORAGE_READ_ERASED ? -EROFS : -EIO;
            goto out;
        }
        lpn = context_word(observed_record + 8204);
        if (lpn >= DR_PAGES) {
            rc = -EROFS;
            goto out;
        }
        index = context_word(old + 4 * DR_RECORD + 4 * (lpn / 2048));
        if (index == U32_MAX) {
            rc = -EROFS;
            goto out;
        }
        if (read_token(index, source_index, source_index + 8192)) {
            rc = -EIO;
            goto out;
        }
        source = context_word(source_index + 4 * (lpn % 2048));
        if (source / 1024 != victim) {
            rc = -EROFS;
            goto out;
        }
        if (read_token(source, actions.data_footer, actions.data_footer + 8192)) {
            rc = -EIO;
            goto out;
        }
        if (k93_data_gc_move(update, victim, lpn, source, index, source_index, actions.data_footer,
                             actions.index_footer) ||
            update->data_token != token || memcmp(actions.index_footer, observed_record, DR_RECORD)) {
            rc = -EROFS;
            goto out;
        }
        moves[moves_done++] = (struct k93_data_move){.lpn = lpn, .source = source, .target = token};
    }
    for (unsigned i = i0; i < i1; ++i) {
        u32 token = index_block * 1024 + i, lpn, source;
        rc = read_token(token, observed_record, observed_record + 8192);
        if (rc) {
            rc = rc == K93_STORAGE_READ_ERASED ? -EROFS : -EIO;
            goto out;
        }
        lpn = context_word(observed_record + 8204);
        if (lpn >= DR_PAGES || lpn % 2048) {
            rc = -EROFS;
            goto out;
        }
        source = context_word(old + 4 * DR_RECORD + 4 * (lpn / 2048));
        if (source == U32_MAX) {
            rc = -EROFS;
            goto out;
        }
        if (read_token(source, source_index, source_index + 8192)) {
            rc = -EIO;
            goto out;
        }
        rc = data ? k93_data_gc_index(update, lpn / 2048, source, source_index, moves, moves_done)
                  : k93_gc_move(update, victim, lpn / 2048, source, source_index);
        if (rc || update->index_token != token || memcmp(update->index, observed_record, DR_RECORD)) {
            rc = -EROFS;
            goto out;
        }
    }
    rc = data ? k93_data_gc_finish_moves(update, victim)
              : k93_gc_check_moves(update, victim, live - (i1 - i0));
    rc = rc ? -EROFS : 0;
out:
    kvfree(moves);
    return rc;
}
