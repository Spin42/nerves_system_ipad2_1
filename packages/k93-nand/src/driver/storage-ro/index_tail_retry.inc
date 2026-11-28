/* SPDX-License-Identifier: GPL-2.0-only */
/* Retry only before a dirty marker and only for the open index block. */
static int publish_with_index_retry(const struct k93_cached_page *pages, unsigned wanted,
                                    unsigned *written, const u16 controls[3], unsigned indexes)
{
    bool pre_marker;
    int rc;

    capture_index_rejection = false;
    rejected_index_token = U32_MAX;
    rc = publish_checked_pages(pages, wanted, written, controls, indexes, U32_MAX);
    pre_marker = capture_index_rejection;
    capture_index_rejection = false;
    if (rc != -EIO || !pre_marker || failed || rejected_index_token == U32_MAX ||
        rejected_index_token / 1024 != context_word(context_capture + 24))
        return rc;

    memset(blank_pages.slots, 0, sizeof(blank_pages.slots));
    return publish_checked_pages(pages, 1, written, controls, 1, rejected_index_token);
}
