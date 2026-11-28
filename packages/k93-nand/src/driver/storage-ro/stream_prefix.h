/* SPDX-License-Identifier: GPL-2.0-only */
/* Only the stream rollover admission can consume these observations. The
 * normal page-program path still requires its own blank destination check.
 * The VFL translation is fixed for this module load. Its physical lanes
 * are checked for aliases before collecting and before using any prefix. */
struct stream_blank_prefix {
    u32 key;
    unsigned pages;
    bool rejected;
};
static struct stream_blank_prefix stream_prefix[2];

static inline void forget_stream_prefix(u32 token)
{
    for (unsigned i = 0; i < 2; ++i)
        if (stream_prefix[i].key == token / 1024 + 1)
            stream_prefix[i] = (struct stream_blank_prefix){};
}
