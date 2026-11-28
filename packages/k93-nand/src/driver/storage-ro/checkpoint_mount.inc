/* SPDX-License-Identifier: GPL-2.0-only */
/* An independent data scan may see an uncommitted page. Both LwVM
 * copies must still describe the exact Linux partition in the old map. */
static int recovery_partition_matches(void)
{
    u32 index = context_word(context_capture + 4 * DR_RECORD);
    int rc;
    if (index == U32_MAX)
        return -EROFS;
    rc = read_token(index, source_index, source_index + 8192);
    if (rc)
        return -EIO;
    for (unsigned copy = 0; copy < 2; ++copy) {
        u32 lpn = copy ? 2047 : 0, token;
        u32 scanned = recovered_map.tokens[lpn];
        if (k93_data_token(source_index, source_index + 8192, lpn, &token) || scanned == U32_MAX)
            return -EROFS;
        if (token == scanned)
            continue;
        if (read_token(token, observed_record, observed_record + 8192) ||
            read_token(scanned, vfl_scratch, vfl_scratch_meta))
            return -EIO;
        if (k93_data_matches(observed_record + 8192, lpn) || k93_data_matches(vfl_scratch_meta, lpn) ||
            memcmp(observed_record, vfl_scratch, 4096))
            return -EROFS;
    }
    return 0;
}

static int choose_linux_mapping(void)
{
    bool snapshot = !memcmp(context_capture, "CX01", 4);
    bool allow_repair = audit_dirty && !readonly_recovery;
    int rc;
    if (snapshot) {
        rc = verify_checkpoint_map(context_capture, selected_context_token);
        if (rc == -EUCLEAN && !context_recovery) {
            /* A readable tear in the terminal row can retain the native
             * tag. Prefer the marked, verified predecessor to a raw scan
             * that can include uncommitted rows or resurrect old holes. */
            u32 start = selected_context_token;
            u64 generation = get_unaligned_le64(context_capture + 8192) >> 16;
            for (unsigned i = 0; i < 3; ++i) {
                if (get_unaligned_le16(vfl_snapshot + 0x54 + 2 * i) != start / 1024)
                    continue;
                u32 previous = get_unaligned_le16(vfl_snapshot + 0x54 + 2 * ((i + 2) % 3));
                rc = capture_predecessor(start, previous, generation);
                if (!rc)
                    rc = verify_checkpoint_map(context_capture, selected_context_token);
                if (rc == -ENODATA)
                    rc = -EUCLEAN;
                break;
            }
        }
        if (rc && rc != -EUCLEAN)
            return rc;
        if (rc) {
            /* Salvage from independently tagged data if the directory fails. */
            context_ready = false;
            context_recovery = true;
            snapshot = false;
        }
    }
    if (!context_recovery) {
        if (!context_ready || !snapshot)
            return -ENODATA;
        /* A blank marker is authoritative only at the end of this control
         * log. A missing marker in front of a later publication is damage. */
        for (u32 t = selected_context_token + 11; t / 1024 == selected_context_token / 1024; ++t) {
            rc = read_token(t, vfl_scratch, vfl_scratch_meta);
            if (rc == K93_STORAGE_READ_ERASED)
                continue;
            if (rc != K93_STORAGE_READ_DATA)
                return -EIO;
            context_ready = false;
            context_recovery = true;
            snapshot = false;
            break;
        }
        if (!context_recovery)
            return 0;
    }
    readonly_recovery = true;
    if (!snapshot)
        return rebuild_recovery_map();

    if (allow_repair) {
        rc = rebuild_recovery_map();
        if (rc == -EINVAL || rc == -ENODATA || rc == -EUCLEAN)
            goto readonly_snapshot;
        if (rc)
            return rc;
        rc = recovery_partition_matches();
        if (rc == -EROFS)
            goto readonly_snapshot;
        if (rc)
            return rc;
        rc = discover_partition();
        if (rc || volume_partition.bytes != (1ULL << 30))
            return rc ? rc : -EINVAL;
        rc = recover_checkpoint();
        checkpoint_scan = false;
        if (!rc) {
            rc = verify_checkpoint_map(context_capture, selected_context_token);
            if (rc)
                return rc;
            readonly_recovery = false;
            return 0;
        }
        if (rc != -EROFS || failed || controller_retained || pending)
            return rc;
    }
readonly_snapshot:
    /* Use only the verified committed directory. A newer data page from
     * an interrupted append must not shadow it in a recovery scan. */
    vfree(recovered_map.tokens);
    recovered_map.tokens = NULL;
    recovery_ready = false;
    context_ready = true;
    volume_partition.valid = false;
    cached_data = cached_index = U32_MAX;
    return 0;
}

static int open_linux_mapping(int header_result)
{
    int rc = header_result;
    if (rc == -EUCLEAN || rc == -ENODATA) {
        /* A malformed control page must not leave a partly filled capture
         * eligible for repair. A tagged scan may still serve salvage reads. */
        memset(context_capture, 0, sizeof(context_capture));
        context_ready = false;
        context_recovery = true;
        selected_context_token = U32_MAX;
        rc = 0;
    }
    if (!rc) {
        checkpoint_scan = true;
        rc = choose_linux_mapping();
        checkpoint_scan = false;
    }
    return rc;
}
