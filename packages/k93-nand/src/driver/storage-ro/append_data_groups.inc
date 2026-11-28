/* SPDX-License-Identifier: GPL-2.0-only */
static bool data_four;
static unsigned data_four_pages;
module_param(data_four, bool, 0644);
module_param(data_four_pages, uint, 0444);
MODULE_PARM_DESC(data_four, "Pipeline four independent file-data pages and verify before publishing their index");

static const u8 *staged_data_record(unsigned page)
{
    const struct k93_program_page *src = page ? &extra_pages[page - 1] : &pending->data;
    /* The wire record starts after the transport coordinates and includes
     * all native metadata. Each page has its own coordinates. */
    static_assert(offsetof(struct k93_program_page, metadata) ==
                  offsetof(struct k93_program_page, main) + NW_MAIN);
    return (const u8 *)src + offsetof(struct k93_program_page, main);
}

/* Write each group in native sequence order. All groups share the dirty
 * marker and final checkpoint. Only already-open streams admit this path. */
static int append_page_groups(unsigned count, unsigned groups)
{
    unsigned page = 0, group;
    for (group = 0; group < groups; ++group) {
        bool last = group + 1 == groups;
        unsigned end = last ? count : earlier_indexes[group].data_end;
        const u8 *index = last ? pending->index : earlier_indexes[group].record;
        while (page < end) {
            const u8 *record = staged_data_record(page);
            if (end - page >= 4 && READ_ONCE(pair_program) && READ_ONCE(pair_read) && READ_ONCE(data_four)) {
                const u8 *body[4] = {record, staged_data_record(page+1),
                                     staged_data_record(page+2), staged_data_record(page+3)};
                int rc = append_record_four(pending->data_token + page, body);
                if (rc < 0)
                    return rc;
                if (!rc) {
                    data_four_pages += 4;
                    page += 4;
                    continue;
                }
            }
            if (READ_ONCE(pair_program) && page + 1 < end) {
                if (append_record_pair(pending->data_token + page, record, staged_data_record(page+1),
                                       &paired_data_pages))
                    return -EIO;
                page += 2;
                continue;
            }
            if (append_record(pending->data_token + page, record))
                return -EIO;
            ++page;
        }
        if (append_record(pending->index_token + group, index))
            return -EIO;
    }
    return 0;
}

