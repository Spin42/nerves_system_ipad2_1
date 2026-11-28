// SPDX-License-Identifier: GPL-2.0-only
#include "dirty_recovery.h"
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif
#define EMPTY 0xffffffffU
static u64 field(const u8 *p, unsigned bytes)
{
    u64 value = 0;
    while (bytes) value = (value << 8) | p[--bytes];
    return value;
}
static int check_stream(const struct dirty_image *im, unsigned stream, u64 sequence)
{
    unsigned slot, cursor = field(im->cp[0] + (stream ? 0x70 : 0x6e), 2);
    u64 previous = 0;
    if (cursor > 1023) return -1;
    for (slot = 0; slot < 2048; slot++) {
        u32 reverse = field(im->cp[1+stream] + 4*slot, 4);
        if (slot >= cursor) {
            if (reverse != EMPTY || (slot < 1024 && field(im->stream[stream][slot], 4) != 1))
                return -1;
        } else {
            const u8 *record = im->stream[stream][slot];
            u64 generation = field(record+6, 6);
            if (field(record, 4) || record[4] != (stream ? 0x1e : 0) ||
                reverse != field(record+16, 4) || reverse >= DR_PAGES ||
                (stream && reverse % 2048) || generation >= sequence ||
                (slot && generation <= previous)) return -1;
            previous = generation;
        }
    }
    return 0;
}
static int in_stream(const struct dirty_image *im, u32 token, unsigned index)
{
    u32 block = token / 1024, slot = token % 1024;
    u32 active = field(im->cp[0] + (index ? 24 : 12), 4);
    if (block >= DR_BLOCKS || slot == 1023) return 0;
    if (block == active)
        return slot < field(im->cp[0] + (index ? 0x70 : 0x6e), 2);
    return im->cp[5][block] == (index ? 0x40 : 1);
}
int k93_dirty_unchanged(const struct dirty_image *im, struct dirty_counts *counts)
{
    u32 b, w, i, controls = 0, free = 0, data = 0, indexes = 0;
    u32 start = field(im->start, 4), ab = field(im->cp[0]+12, 4), ai = field(im->cp[0]+24, 4);
    u64 sequence = field(im->cp[0]+16, 8);
    if (start >= DR_BLOCKS*1024 || (start%1024)%11 || start%1024 > 1012 ||
        ab >= DR_BLOCKS || ai >= DR_BLOCKS || im->cp[5][ab] != 4 || im->cp[5][ai] != 0x20 ||
        im->cp[5][start/1024] != 0x10 || memcmp(im->cp[0], "CX01", 4) ||
        field(im->cp[0]+8, 4) != DR_PAGES || !sequence || sequence >= 0xfffffffffffeULL ||
        sequence != field(im->cp[0]+28, 8) || im->cp[0][8192] != 0x1f ||
        field(im->cp[0]+8194,6) >= 0xfffffffffffeULL) return -1;
    for (i = 1; i < 10; i++)
        if (memcmp(im->cp[i]+8192, im->cp[0]+8192, 16)) return -1;
    if (check_stream(im, 0, sequence) || check_stream(im, 1, sequence)) return -1;
    memset(counts, 0, sizeof(*counts));
    for (w = 0; w < DR_WINDOWS; w++) {
        u32 index = field(im->cp[4]+4*w,4);
        const u8 *page = im->index[w];
        if (index != EMPTY) {
            if (!in_stream(im,index,1) || w*2048 >= DR_PAGES || page[8192]!=0x1e ||
                field(page+8204,4)!=2048*w || field(page+8194,6)>=sequence) return -1;
            counts->index[index/1024]++;
            counts->windows++;
        }
        for (i = 0; i < 2048 && 2048*w+i < DR_PAGES; i++) {
            u32 old = field(page+4*i,4), scanned = im->recovered[2048*w+i];
            if (scanned != EMPTY && !in_stream(im,scanned,0)) return -1;
            if (old == EMPTY) {
                if (scanned != EMPTY) counts->stale++;
            } else {
                if (index == EMPTY || old != scanned) return -1;
                counts->data[old/1024]++;
                counts->mapped++;
            }
        }
    }
    for (b = 0; b < DR_BLOCKS; b++) {
        const u8 *head = im->heads[b];
        unsigned kind = im->cp[5][b], type;
        if (field(head,4)!=b || counts->data[b]!=field(im->cp[9]+2*b,2) ||
            counts->index[b]!=field(im->cp[8]+2*b,2)) return -1;
        if (kind == 0xff) {
            if (field(head+4,4)!=1) return -1;
            free++;
            continue;
        }
        switch (kind) {
        case 4: case 1:
            if (kind == 4 && b != ab) return -1;
            type = 0; data++; break;
        case 0x20: case 0x40:
            if (kind == 0x20 && b != ai) return -1;
            type = 0x1e; indexes++; break;
        case 0x10: case 2:
            if (kind == 0x10 && b != start/1024) return -1;
            type = 0x1f; controls++; break;
        default: return -1;
        }
        if (field(head+4,4) || head[8] != type ||
            (type != 0x1f && field(head+10,6)>=sequence)) return -1;
    }
    return controls == 3 && data == field(im->cp[0]+44,4) && indexes == field(im->cp[0]+48,4) &&
        free == field(im->cp[0]+36,4)+field(im->cp[0]+40,4) &&
        free == field(im->cp[3]+0x50,8) && counts->mapped == field(im->cp[3]+0x40,8) ? 0 : -1;
}
