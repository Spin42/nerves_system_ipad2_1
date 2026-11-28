/* SPDX-License-Identifier: GPL-2.0-only */
#include "img3.h"

#define HEADER 20

static unsigned word(const unsigned char *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24;
}

static void put(unsigned char *p, unsigned value)
{
    p[0] = value & 0xff;
    p[1] = value >> 8 & 0xff;
    p[2] = value >> 16 & 0xff;
    p[3] = value >> 24;
}

static int tag_is(const unsigned char *p, const char *name)
{
    return p[0] == name[3] && p[1] == name[2] && p[2] == name[1] && p[3] == name[0];
}

/* Walks the template; with out set, also writes the result. */
static unsigned long wrap(const unsigned char *t, unsigned long size, const unsigned char *payload,
                          unsigned long payload_size, unsigned char *out)
{
    unsigned long at = HEADER, written = HEADER, padded = (payload_size + 15) & ~15UL, i;
    int data = 0;
    if (size < HEADER || !tag_is(t, "Img3"))
        return 0;
    while (at + 12 <= size) {
        unsigned long total = word(t + at + 4);
        if (total < 12 || total > size - at)
            return 0;
        if (tag_is(t + at, "DATA")) {
            if (out) {
                for (i = 0; i < 4; ++i)
                    out[written + i] = t[at + i];
                put(out + written + 4, (unsigned)(12 + padded));
                put(out + written + 8, (unsigned)payload_size);
                for (i = 0; i < payload_size; ++i)
                    out[written + 12 + i] = payload[i];
                for (; i < padded; ++i)
                    out[written + 12 + i] = 0;
            }
            written += 12 + padded;
            data = 1;
        } else if (!tag_is(t + at, "KBAG")) {
            if (out)
                for (i = 0; i < total; ++i)
                    out[written + i] = t[at + i];
            written += total;
        }
        at += total;
    }
    if (!data)
        return 0;
    if (out) {
        for (i = 0; i < 4; ++i)
            out[i] = t[i];
        put(out + 4, (unsigned)written);
        put(out + 8, (unsigned)(written - HEADER));
        put(out + 12, 0);
        for (i = 16; i < 20; ++i)
            out[i] = t[i];
    }
    return written;
}

unsigned long img3_wrapped_size(const unsigned char *t, unsigned long size, unsigned long payload_size)
{
    return wrap(t, size, 0, payload_size, 0);
}

int img3_wrap(const unsigned char *t, unsigned long size, const unsigned char *payload,
              unsigned long payload_size, unsigned char *out)
{
    return wrap(t, size, payload, payload_size, out) ? 0 : -1;
}
