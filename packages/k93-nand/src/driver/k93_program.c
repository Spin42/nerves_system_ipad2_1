/* SPDX-License-Identifier: GPL-2.0-only */
#include "k93_program.h"
#include "k93_block_alloc.h"
#include "k93_index_gc.h"
#include "k93_data_gc.h"
#include "storage-ro/context.h"
#include "k93_metadata.h"
#include "k93_row.h"
#ifdef __KERNEL__
#include <linux/string.h>
#else
#include <string.h>
#endif

int k93_prepare_data_program(const struct k93_vfl_map *map, uint32_t token,
                             uint32_t lpn, uint64_t counter, uint32_t flags,
                             const uint8_t *data, size_t length,
                             struct k93_program_page *out)
{
    struct k93_vfl_entry physical;
    uint32_t page, row;
    unsigned int i;
    uint8_t record[16] = {0};
    uint64_t sequence;

    if (!out || !data || length != sizeof(out->main) ||
        !map || !map->entries || map->banks != 4 || map->physical_blocks != 2048 ||
        map->virtual_blocks != 1952 || map->pages_per_block != 256 ||
        map->count != 4 * 1952 || token % 1024 == 1023 ||
        lpn >= 1985640 || counter >= 0xfffffffffffeULL ||
        (flags != 0 && flags != 0x200))
        return -1;
    if (k93_vfl_translate(map, token, &physical, &page) || physical.bank >= 4 ||
        !k93_ppn_encode_row(physical.bank / 2, physical.block, page, 0, &row))
        return -1;

    /* CX01 fresh data record. A relocation can carry a different auxiliary
     * word at offset 8 and must preserve its original metadata. */
    sequence = counter + 1;
    for (i = 0; i < 6; ++i)
        record[2 + i] = (uint8_t)(sequence >> (8 * i));
    memcpy(record + 8, record + 4, 4);
    for (i = 0; i < 4; ++i)
        record[12 + i] = (uint8_t)(lpn >> (8 * i));
    if (flags && !k93_ppn_xor_metadata(row, record, sizeof(record)))
        return -1;

    out->bus = physical.bank % 2;
    out->row = row;
    memcpy(out->main, data, length);
    memcpy(out->metadata, record, sizeof(record));
    return 0;
}

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 |
           (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t read_le64(const uint8_t *p)
{
    return read_le32(p) | (uint64_t)read_le32(p + 4) << 32;
}

int k93_prepare_clean_append(const struct k93_vfl_map *map,
                             const uint8_t *checkpoint, size_t checkpoint_bytes,
                             uint32_t lpn, const uint8_t *data, size_t length,
                             uint32_t *token, struct k93_program_page *out)
{
    const size_t stride = 8192 + 16;
    uint32_t block, slot, candidate;
    uint64_t data_counter, index_counter, counter;
    unsigned int i;

    if (!checkpoint || !token || checkpoint_bytes != 10 * stride ||
        memcmp(checkpoint, "CX01", 4) || read_le32(checkpoint + 4) != 3 ||
        read_le32(checkpoint + 8) != 1985640 || checkpoint[8192] != 0x1f)
        return -1;
    for (i = 1; i < 10; ++i)
        if (memcmp(checkpoint + i * stride + 8192, checkpoint + 8192, 16))
            return -1;

    block = read_le32(checkpoint + 12);
    slot = checkpoint[0x6e] | (uint32_t)checkpoint[0x6f] << 8;
    if (block >= 1952 || !slot || slot >= 1023 ||
        checkpoint[5 * stride + block] != 4 ||
        read_le32(checkpoint + stride + 4 * slot) != 0xffffffffU)
        return -1;
    data_counter = read_le64(checkpoint + 16);
    index_counter = read_le64(checkpoint + 28);
    counter = data_counter > index_counter ? data_counter : index_counter;
    if (counter >= 0xfffffffffffdULL)
        return -1;

    /* The clean-to-dirty transition consumes a sequence before the data
     * encoder increments it again. Fresh whole-disk writes use flags zero. */
    candidate = block * 1024 + slot;
    if (k93_prepare_data_program(map, candidate, lpn, counter + 1, 0,
                                 data, length, out))
        return -1;
    *token = candidate;
    return 0;
}

static uint16_t read_le16(const uint8_t *p)
{
    return p[0] | (uint16_t)p[1] << 8;
}

static void store_le(uint8_t *p, uint64_t value, unsigned int width)
{
    unsigned int i;

    for (i = 0; i < width; ++i)
        p[i] = value >> (8 * i);
}

/* A collector-aware caller may publish an empty closed block. A separate
 * verified collection then returns it to the free pool. */
static int can_move(const uint8_t *classes, const uint8_t *counts,
                    uint32_t from, uint32_t to, uint8_t closed_class, int allow_last)
{
    uint32_t src = from / 1024, dst = to / 1024;
    uint16_t live;

    if (src >= 1952 || dst >= 1952 || from % 1024 == 1023 || from == to)
        return 0;
    live = read_le16(counts + 2 * src);
    if (!live || live > 1023)
        return 0;
    return src == dst || (classes[src] == closed_class && (live > 1 || allow_last) &&
                          read_le16(counts + 2 * dst) < 1023);
}

static void move_count(uint8_t *counts, uint32_t from, uint32_t to)
{
    uint8_t *dst = counts + 2 * (to / 1024);
    uint8_t *src;

    if (from == 0xffffffffU) {
        store_le(dst, read_le16(dst) + 1, 2);
        return;
    }
    src = counts + 2 * (from / 1024);
    if (src != dst) {
        store_le(src, read_le16(src) - 1, 2);
        store_le(dst, read_le16(dst) + 1, 2);
    }
}

/* Select only a successor already in the VFL control ring. A wear-level
 * replacement that changes VFL membership needs a separate transaction. */
static int control_successor(const uint8_t *checkpoint, uint32_t active,
                             const uint16_t controls[3], uint32_t *next)
{
    const size_t stride = K93_CHECKPOINT_RECORD_BYTES;
    const uint8_t *classes = checkpoint + 5 * stride;
    unsigned i, found = 3;
    if (!controls)
        return -1;
    for (i = 0; i < 3; ++i) {
        unsigned block = controls[i];
        if (block >= 1952 || block == controls[(i + 1) % 3] ||
            classes[block] != (block == active ? 0x10 : 2) ||
            read_le16(checkpoint + 8 * stride + 2 * block) ||
            read_le16(checkpoint + 9 * stride + 2 * block))
            return -1;
        if (block == active)
            found = i;
    }
    if (found == 3)
        return -1;
    *next = controls[(found + 1) % 3];
    return 0;
}

static void add_action(struct k93_block_actions *actions, uint32_t kind, uint32_t token)
{
    if (actions) {
        actions->ops[actions->count].kind = kind;
        actions->ops[actions->count++].token = token;
    }
}

/* Slot 1023 holds the complete reverse-map page. Closing the old block and
 * claiming an already-erased successor consume no additional sequence. */
static int prepare_block(struct k93_clean_update *out, struct k93_block_actions *actions,
                         int index, uint64_t sequence, uint32_t *token)
{
    uint8_t *header = out->checkpoint[0], *stats = out->checkpoint[3];
    uint8_t *reverse = out->checkpoint[1 + index], *classes = out->checkpoint[5];
    uint8_t *block_field = header + (index ? 24 : 12);
    uint8_t *slot_field = header + (index ? 0x70 : 0x6e);
    uint32_t block = read_le32(block_field), slot = read_le16(slot_field);
    uint8_t *free_count = header + (index ? 40 : 36);
    uint8_t *used_count = header + (index ? 48 : 44);
    uint8_t open_class = index ? 0x20 : 4;
    uint32_t next;
    uint8_t *footer;

    if (block >= 1952 || slot > 1023 || classes[block] != open_class)
        return -1;
    if (slot == 1023) {
        if (!actions || read_le32(free_count) < 2 || read_le32(used_count) >= 1952 ||
            !read_le64(stats + 0x50) ||
            k93_select_free_block((const uint8_t *)out->checkpoint, sizeof(out->checkpoint), &next))
            return -1;
        footer = index ? actions->index_footer : actions->data_footer;
        memcpy(footer, reverse, 8192);
        memset(footer + 8192, 0, 16);
        footer[8192] = index ? 0x1d : 0x1c;
        store_le(footer + 8200, sequence, 4);
        store_le(footer + 8204, 0xffffffffU, 4);
        add_action(actions, index ? K93_INDEX_FOOTER : K93_DATA_FOOTER, block * 1024 + 1023);
        classes[block] = index ? 0x40 : 1;
        classes[next] = open_class;
        store_le(free_count, read_le32(free_count) - 1, 4);
        store_le(used_count, read_le32(used_count) + 1, 4);
        store_le(stats + 0x50, read_le64(stats + 0x50) - 1, 8);
        memset(reverse, 0xff, 8192);
        store_le(block_field, next, 4);
        block = next;
        slot = 0;
    }
    if (read_le32(reverse + 4 * slot) != 0xffffffffU)
        return -1;
    *token = block * 1024 + slot;
    store_le(slot_field, slot + 1, 2);
    add_action(actions, index ? K93_APPEND_INDEX : K93_APPEND_DATA, *token);
    return 0;
}

static void set_wear(struct k93_clean_update *out, uint32_t block, uint32_t wear)
{
    uint32_t offset = 4 * block;

    store_le(out->checkpoint[7] + offset, wear, 4);
    /* Native serialization reuses the wear buffer for both halfword tables. */
    if (offset >= 1952 * 2) {
        memcpy(out->checkpoint[8] + offset, out->checkpoint[7] + offset, 4);
        memcpy(out->checkpoint[9] + offset, out->checkpoint[7] + offset, 4);
    }
}

static void prepare_publication(struct k93_clean_update *out, const uint8_t *checkpoint,
                                uint32_t start, uint64_t generation, uint32_t successor)
{
    const size_t stride = K93_CHECKPOINT_RECORD_BYTES;
    int rollover = start % 1024 == 1012;
    unsigned int i;

    out->marker_token = start + 10;
    out->checkpoint_token = rollover ? successor * 1024 : start + 11;
    memcpy(out->marker, checkpoint + 2 * stride, 8192);
    memset(out->marker + 8192, 0, 16);
    out->marker[8192] = 0x1f;
    store_le(out->marker + 8194, generation, 6);

    for (i = 0; i < 10; ++i) {
        uint8_t *meta = out->checkpoint[i] + 8192;
        memcpy(meta, out->marker + 8192, 16);
        store_le(meta + 2, generation + 1, 6);
    }
    if (rollover) {
        ++out->checkpoint[0][0x9d];
        out->checkpoint[5][start / 1024] = 2;
        out->checkpoint[5][successor] = 0x10;
        set_wear(out, successor, read_le32(out->checkpoint[7] + 4 * successor) + 1);
    }
}

static int validate_source_index(uint32_t old_index, uint32_t window, const uint8_t *index)
{
    unsigned i;
    if (old_index == 0xffffffffU) {
        /* An absent directory entry has no physical index. The survey
         * represents it with a full FF sentinel, never a NAND read. */
        for (i = 0; i < K93_CHECKPOINT_RECORD_BYTES; ++i)
            if (index[i] != 0xff)
                return -1;
    } else if (index[8192] != 0x1e || read_le32(index + 8192 + 12) != window * 2048) {
        return -1;
    }
    return 0;
}

/* Stage one data record and its replacement native index. Both append slots
 * have been allocated in the working checkpoint; its control generation is
 * published once after the complete set of data and index writes. */
static int stage_replacement(const struct k93_vfl_map *map, struct k93_clean_update *out,
                             uint32_t new_data, uint32_t new_index, uint32_t lpn,
                             uint32_t old_index, const uint8_t *index, const uint8_t *payload,
                             size_t length, uint64_t sequence, int allow_last,
                             struct k93_program_page *record)
{
    const uint8_t *classes = out->checkpoint[5];
    const uint8_t *data_counts = out->checkpoint[9], *index_counts = out->checkpoint[8];
    uint8_t *stats = out->checkpoint[3];
    uint32_t window = lpn / 2048, offset = (lpn % 2048) * 4;
    uint32_t old_data = read_le32(index + offset);
    int fresh_index = old_index == 0xffffffffU;
    if (fresh_index ? read_le16(index_counts + 2 * (new_index / 1024)) >= 1023 :
        !can_move(classes, index_counts, old_index, new_index, 0x40, allow_last))
        return -1;
    if (old_data == 0xffffffffU ?
        read_le16(data_counts + 2 * (new_data / 1024)) >= 1023 :
        !can_move(classes, data_counts, old_data, new_data, 1, allow_last))
        return -1;

    if (k93_prepare_data_program(map, new_data, lpn, sequence + 1, 0, payload, length, record))
        return -1;

    memcpy(out->index, index, 8192);
    store_le(out->index + offset, new_data, 4);
    memset(out->index + 8192, 0, 16);
    out->index[8192] = 0x1e;
    store_le(out->index + 8194, sequence + 3, 6);
    store_le(out->index + 8204, window * 2048, 4);

    /* Preserve the prior checkpoint's padding and controller-supplied
     * statistics. Only the mapping and transaction fields change. */
    store_le(out->checkpoint[0] + 16, sequence + 4, 8);
    store_le(out->checkpoint[0] + 28, sequence + 4, 8);
    store_le(out->checkpoint[1] + 4 * (new_data % 1024), lpn, 4);
    store_le(out->checkpoint[2] + 4 * (new_index % 1024), window * 2048, 4);
    /* Native once-per-page write and one-page request statistics. */
    store_le(out->checkpoint[3] + 0x10, read_le64(stats + 0x10) + 1, 8);
    store_le(out->checkpoint[3] + 0xc8, read_le64(stats + 0xc8) + 1, 8);
    if (old_data == 0xffffffffU) {
        /* Native statistics count first-time mappings. */
        store_le(out->checkpoint[3] + 0x40, read_le64(stats + 0x40) + 1, 8);
    }
    if (fresh_index) {
        store_le(out->checkpoint[3] + 0x48, read_le64(stats + 0x48) + 1, 8);
    }
    store_le(out->checkpoint[4] + 4 * window, new_index, 4);
    /* The serializer reuses its directory buffer for the 1952 byte class
     * table. The unused tail therefore carries the updated directory slot. */
    if (4 * window >= 1952)
        store_le(out->checkpoint[5] + 4 * window, new_index, 4);
    move_count(out->checkpoint[8], old_index, new_index);
    move_count(out->checkpoint[9], old_data, new_data);
    return 0;
}

/* A directory entry describes a single physical index page. Check every
 * reference to this block against the live count and reject aliased slots. */
static int gc_check_index_block(const uint8_t *cp, uint32_t block)
{
    const size_t stride = K93_CHECKPOINT_RECORD_BYTES;
    const uint8_t *directory = cp + 4 * stride;
    uint32_t seen[32] = {0}, count = 0, window;
    int active = block == read_le32(cp + 24);
    uint32_t end = active ? read_le16(cp + 0x70) : 1023;

    if (end > 1023 || read_le16(cp + 9 * stride + 2 * block))
        return -1;
    for (window = 0; window < 976; ++window) {
        uint32_t token = read_le32(directory + 4 * window);
        uint32_t slot = token % 1024, mask = 1U << (slot % 32);

        if (token / 1024 != block)
            continue;
        if (slot >= end || (seen[slot / 32] & mask) ||
            (active && read_le32(cp + 2 * stride + 4 * slot) != window * 2048))
            return -1;
        seen[slot / 32] |= mask;
        ++count;
    }
    return count == read_le16(cp + 8 * stride + 2 * block) ? 0 : -1;
}

static int prepare_update(const struct k93_vfl_map *map,
                             const uint8_t *checkpoint, size_t checkpoint_bytes,
                             uint32_t start, uint32_t lpn, uint32_t old_index,
                             const uint8_t *index, size_t index_bytes,
                             const uint8_t *payload, size_t length,
                             struct k93_clean_update *out, const uint16_t controls[3],
                             struct k93_block_actions *actions, uint32_t rejected_index)
{
    const struct k93_context_geometry geometry = {3, 1985640, 976, 1, 2048, 0x63};
    struct k93_context_header header;
    const size_t stride = K93_CHECKPOINT_RECORD_BYTES;
    uint32_t new_index, new_data;
    uint32_t window = lpn / 2048;
    uint32_t successor = 0;
    int rollover = start % 1024 == 1012;
    uint64_t sequence;
    unsigned int i;

    if (!out || !checkpoint || checkpoint_bytes != 10 * stride ||
        !index || index_bytes != stride || lpn >= geometry.logical_pages ||
        start % 1024 % 11 || start % 1024 > 1012 ||
        k93_context_parse(checkpoint, checkpoint + 8192, &geometry, start,
                          1952 * 1024, &header) ||
        header.generation >= 0xfffffffffffeULL ||
        read_le32(checkpoint + 0x34) != 10 ||
        old_index != read_le32(checkpoint + 4 * stride + 4 * window))
        return -1;
    if (rollover && (control_successor(checkpoint, start / 1024, controls, &successor) ||
                     read_le32(checkpoint + 7 * stride + 4 * successor) == 0xffffffffU))
        return -1;
    if (validate_source_index(old_index, window, index))
        return -1;

    if (checkpoint[5 * stride + start / 1024] != 0x10 ||
        (!actions && !read_le16(checkpoint + 0x6e)))
        return -1;
    for (i = 1; i < 10; ++i)
        if (memcmp(checkpoint + i * stride + 8192, checkpoint + 8192, 16))
            return -1;
    sequence = read_le64(checkpoint + 16);
    if (sequence < read_le64(checkpoint + 28))
        sequence = read_le64(checkpoint + 28);
    if (sequence >= 0xfffffffffffbULL)
        return -1;
    memcpy(out->checkpoint, checkpoint, checkpoint_bytes);
    if (actions)
        actions->count = 0;
    if (rejected_index != 0xffffffffU) {
        uint32_t block = read_le32(checkpoint + 24), cursor = read_le16(checkpoint + 0x70);
        const uint8_t *reverse = checkpoint + 2 * stride;
        if (!actions || !controls || block >= 1952 || !cursor || cursor >= 1023 ||
            rejected_index / 1024 != block || rejected_index % 1024 < cursor ||
            rejected_index % 1024 == 1023 || block == read_le32(checkpoint + 12) ||
            checkpoint[5 * stride + block] != 0x20 || read_le32(checkpoint + 40) < 2 ||
            control_successor(checkpoint, start / 1024, controls, &successor) ||
            gc_check_index_block(checkpoint, block))
            return -1;
        for (i = 0; i < 8192 / 4; ++i) {
            uint32_t base = read_le32(reverse + 4 * i);
            if (i < cursor ? (base >= 1985640 || base % 2048) : base != 0xffffffffU)
                return -1;
        }
        /* Close from the original reverse table. Only the private encoder
         * cursor sees a full block. No record is assigned to a skipped slot. */
        store_le(out->checkpoint[0] + 0x70, 1023, 2);
    }
    if (prepare_block(out, actions, 0, sequence + 1, &new_data) ||
        prepare_block(out, actions, 1, sequence + 3, &new_index))
        return -1;
    if (stage_replacement(map, out, new_data, new_index, lpn, old_index, index,
                          payload, length, sequence, actions != NULL, &out->data))
        return -1;
    out->data_token = new_data;
    out->index_token = new_index;
    prepare_publication(out, checkpoint, start, header.generation, successor);
    return 0;
}

int k93_prepare_partition_update(const struct k93_vfl_map *map,
                             const uint8_t *checkpoint, size_t checkpoint_bytes,
                             uint32_t start, uint32_t lpn, uint32_t old_index,
                             const uint8_t *index, size_t index_bytes,
                             const uint8_t *payload, size_t length,
                             struct k93_clean_update *out, const uint16_t controls[3])
{
    return prepare_update(map, checkpoint, checkpoint_bytes, start, lpn, old_index, index,
                          index_bytes, payload, length, out, controls, NULL, 0xffffffffU);
}

int k93_prepare_volume_update(const struct k93_vfl_map *map,
                              const uint8_t *checkpoint, size_t checkpoint_bytes,
                              uint32_t start, uint32_t lpn, uint32_t old_index,
                              const uint8_t *index, size_t index_bytes,
                              const uint8_t *payload, size_t length,
                              struct k93_clean_update *out, const uint16_t controls[3],
                              struct k93_block_actions *actions)
{
    if (!actions || !controls)
        return -1;
    return prepare_update(map, checkpoint, checkpoint_bytes, start, lpn, old_index, index,
                          index_bytes, payload, length, out, controls, actions, 0xffffffffU);
}

int k93_prepare_index_tail_update(const struct k93_vfl_map *map,
                                  const uint8_t *checkpoint, size_t checkpoint_bytes,
                                  uint32_t start, uint32_t lpn, uint32_t old_index,
                                  const uint8_t *index, size_t index_bytes,
                                  const uint8_t *payload, size_t length,
                                  struct k93_clean_update *out, const uint16_t controls[3],
                                  struct k93_block_actions *actions, uint32_t rejected_index)
{
    if (rejected_index == 0xffffffffU)
        return -1;
    return prepare_update(map, checkpoint, checkpoint_bytes, start, lpn, old_index, index,
                          index_bytes, payload, length, out, controls, actions, rejected_index);
}

int k93_prepare_clean_update(const struct k93_vfl_map *map,
                             const uint8_t *checkpoint, size_t checkpoint_bytes,
                             uint32_t start, uint32_t lpn, uint32_t old_index,
                             const uint8_t *index, size_t index_bytes,
                             const uint8_t *payload, size_t length,
                             struct k93_clean_update *out)
{
    return k93_prepare_partition_update(map, checkpoint, checkpoint_bytes,
                                        start, lpn, old_index, index, index_bytes,
                                        payload, length, out, NULL);
}

static int gc_select(const uint8_t *cp, size_t bytes, const uint16_t controls[3],
                     uint32_t *victim, uint32_t *live, int data)
{
    const size_t stride = K93_CHECKPOINT_RECORD_BYTES;
    const struct k93_context_geometry geometry = {3, 1985640, 976, 1, 2048, 0x63};
    struct k93_context_header header;
    uint32_t active_control = 1952, control_next, active_index, active_data;
    uint32_t best = 1952, best_count = 1024, best_wear = 0xffffffffU;
    uint32_t free_blocks = 0, index_blocks = 0, data_blocks = 0;
    uint32_t cursor, data_cursor, block, window;
    const uint8_t *classes;

    if (!cp || bytes != 10 * stride || !victim || !live || !controls ||
        k93_context_parse(cp, cp + 8192, &geometry, 0, 1952 * 1024, &header) ||
        read_le32(cp + 0x34) != 10)
        return -1;
    for (block = 1; block < 10; ++block)
        if (memcmp(cp + block * stride + 8192, cp + 8192, 16))
            return -1;
    active_index = read_le32(cp + 24);
    active_data = read_le32(cp + 12);
    cursor = read_le16(cp + 0x70);
    data_cursor = read_le16(cp + 0x6e);
    classes = cp + 5 * stride;
    if (active_data >= 1952 || active_index >= 1952 || cursor > 1023 || data_cursor > 1023 ||
        classes[active_data] != 4 || classes[active_index] != 0x20)
        return -1;
    for (window = 0; window < 976; ++window) {
        uint32_t token = read_le32(cp + 4 * stride + 4 * window);

        if (token == 0xffffffffU)
            continue;
        block = token / 1024;
        if (window * 2048 >= geometry.logical_pages || block >= 1952 ||
            (classes[block] != 0x40 && block != active_index))
            return -1;
    }
    for (block = 0; block < 1952; ++block) {
        uint32_t count = read_le16(cp + 8 * stride + 2 * block);

        uint32_t data_count = read_le16(cp + 9 * stride + 2 * block);

        if (classes[block] == 0x40 || classes[block] == 0x20) {
            if ((classes[block] == 0x20 && block != active_index) ||
                gc_check_index_block(cp, block))
                return -1;
            ++index_blocks;
        } else if (count) {
            return -1;
        }
        if (classes[block] == 1 || classes[block] == 4) {
            if ((classes[block] == 4 && block != active_data) ||
                data_count > (block == active_data ? data_cursor : 1023))
                return -1;
            ++data_blocks;
        } else if (data_count) {
            return -1;
        }
        if (classes[block] == (data ? 1 : 0x40)) {
            uint32_t wear = read_le32(cp + 7 * stride + 4 * block);
            uint32_t used = data ? data_count : count;
            uint32_t slots = 1023 - (data ? data_cursor : cursor);

            /* ApplePPNFTL 0x80c90960 ranks by live pages, wear, then ID. */
            if (used <= slots && (!data || !used || cursor < 1023) &&
                (used < best_count || (used == best_count && wear < best_wear))) {
                best_count = used;
                best_wear = wear;
                best = block;
            }
        }
        if (classes[block] == 0x10) {
            if (active_control != 1952)
                return -1;
            active_control = block;
        }
        if (classes[block] == 0xff)
            ++free_blocks;
    }
    if (best == 1952 || active_control == 1952 ||
        control_successor(cp, active_control, controls, &control_next) ||
        data_blocks != read_le32(cp + 44) || index_blocks != read_le32(cp + 48) ||
        free_blocks != read_le64(cp + 3 * stride + 0x50) ||
        read_le32(cp + 36) > free_blocks || free_blocks - read_le32(cp + 36) != read_le32(cp + 40))
        return -1;
    *victim = best;
    *live = best_count;
    return 0;
}

static int gc_begin(const uint8_t *cp, size_t bytes, uint32_t start,
                    const uint16_t controls[3], uint32_t victim, struct k93_clean_update *out,
                    int data, int held_zero)
{
    const size_t stride = K93_CHECKPOINT_RECORD_BYTES;
    uint32_t selected, live, control_next;
    uint64_t seq, generation;

    if (!out || start >= 1952 * 1024 || start % 1024 % 11 || start % 1024 > 1012 ||
        gc_select(cp, bytes, controls, &selected, &live, data) ||
        (held_zero ? (victim >= 1952 || live || victim == controls[0] || victim == controls[1] ||
                      victim == controls[2] || cp[5 * stride + victim] != 0x40 ||
                      read_le16(cp + 8 * stride + 2 * victim)) : selected != victim) ||
        control_successor(cp, start / 1024, controls, &control_next) ||
        (start % 1024 == 1012 && read_le32(cp + 7 * stride + 4 * control_next) >= 0xfffffffeU))
        return -1;
    generation = read_le16(cp + 8194) | (uint64_t)read_le32(cp + 8196) << 16;
    seq = read_le64(cp + 16);
    if (seq < read_le64(cp + 28))
        seq = read_le64(cp + 28);
    if (generation >= 0xfffffffffffeULL || seq > 0xfffffffffffeULL - live * (data ? 2 : 1) - 2 ||
        read_le32(cp + 7 * stride + 4 * victim) >= 0xfffffffeU)
        return -1;
    memcpy(out->checkpoint, cp, bytes);
    prepare_publication(out, cp, start, generation, control_next);
    /* Reserve the dirty transition and the final sync. Each move inserts
     * one global sequence immediately before that final sync. */
    store_le(out->checkpoint[0] + 16, seq + 2, 8);
    store_le(out->checkpoint[0] + 28, seq + 2, 8);
    return 0;
}

int k93_gc_select(const uint8_t *cp, size_t bytes, const uint16_t controls[3],
                  uint32_t *victim, uint32_t *live)
{
    return gc_select(cp, bytes, controls, victim, live, 0);
}

int k93_data_gc_select(const uint8_t *cp, size_t bytes, const uint16_t controls[3],
                       uint32_t *victim, uint32_t *live)
{
    return gc_select(cp, bytes, controls, victim, live, 1);
}

int k93_gc_begin(const uint8_t *cp, size_t bytes, uint32_t start,
                 const uint16_t controls[3], uint32_t victim, struct k93_clean_update *out)
{
    return gc_begin(cp, bytes, start, controls, victim, out, 0, 0);
}

/* Other appends can make a second closed block tie at zero while the
 * original victim is being audited. Validate the entire current checkpoint
 * and require the held block itself to still be closed and unreferenced. */
int k93_gc_begin_zero(const uint8_t *cp, size_t bytes, uint32_t start,
                      const uint16_t controls[3], uint32_t victim, struct k93_clean_update *out)
{
    return gc_begin(cp, bytes, start, controls, victim, out, 0, 1);
}

int k93_data_gc_begin(const uint8_t *cp, size_t bytes, uint32_t start,
                      const uint16_t controls[3], uint32_t victim, struct k93_clean_update *out)
{
    if (gc_begin(cp, bytes, start, controls, victim, out, 1, 0))
        return -1;
    /* Original tokens pending index repair, keyed by destination slot.
     * The bitmap after them tracks every consumed victim slot. */
    memset(out->data.main, 0xff, 4096);
    memset(out->data.main + 4096, 0, 128);
    return 0;
}

int k93_gc_move(struct k93_clean_update *out, uint32_t victim, uint32_t window,
                uint32_t source_token, const uint8_t source[K93_CHECKPOINT_RECORD_BYTES])
{
    uint32_t active, slot, replacement;
    uint16_t old_live, new_live;
    uint64_t seq, previous;
    uint8_t *directory;

    if (!out || !source || victim >= 1952 || window >= 976 || window * 2048 >= 1985640 ||
        source_token / 1024 != victim || source_token % 1024 == 1023 ||
        out->checkpoint[5][victim] != 0x40 || source[8192] != 0x1e ||
        read_le32(source + 8204) != window * 2048)
        return -1;
    active = read_le32(out->checkpoint[0] + 24);
    slot = read_le16(out->checkpoint[0] + 0x70);
    directory = out->checkpoint[4] + 4 * window;
    seq = read_le64(out->checkpoint[0] + 28);
    previous = read_le16(source + 8194) | (uint64_t)read_le32(source + 8196) << 16;
    if (active >= 1952 || slot >= 1023 || out->checkpoint[5][active] != 0x20 ||
        read_le32(directory) != source_token ||
        read_le32(out->checkpoint[2] + 4 * slot) != 0xffffffffU ||
        seq >= 0xfffffffffffeULL || previous >= seq ||
        read_le64(out->checkpoint[0] + 16) != seq)
        return -1;
    old_live = read_le16(out->checkpoint[8] + 2 * victim);
    new_live = read_le16(out->checkpoint[8] + 2 * active);
    if (!old_live || new_live > slot)
        return -1;
    replacement = active * 1024 + slot;
    memcpy(out->index, source, K93_CHECKPOINT_RECORD_BYTES);
    out->index[8193] = 0;
    store_le(out->index + 8194, seq, 6);
    out->index_token = replacement;
    store_le(directory, replacement, 4);
    if (4 * window >= 1952)
        store_le(out->checkpoint[5] + 4 * window, replacement, 4);
    store_le(out->checkpoint[2] + 4 * slot, window * 2048, 4);
    store_le(out->checkpoint[0] + 0x70, slot + 1, 2);
    store_le(out->checkpoint[0] + 16, seq + 1, 8);
    store_le(out->checkpoint[0] + 28, seq + 1, 8);
    store_le(out->checkpoint[8] + 2 * victim, old_live - 1, 2);
    store_le(out->checkpoint[8] + 2 * active, new_live + 1, 2);
    return 0;
}

int k93_gc_check_moves(struct k93_clean_update *out, uint32_t victim, uint32_t remaining)
{
    uint32_t active;

    if (!out || victim >= 1952 || out->checkpoint[5][victim] != 0x40 ||
        read_le16(out->checkpoint[8] + 2 * victim) != remaining || read_le16(out->checkpoint[9] + 2 * victim))
        return -1;
    active = read_le32(out->checkpoint[0] + 24);
    if (active >= 1952 || out->checkpoint[5][active] != 0x20 ||
        gc_check_index_block((const uint8_t *)out->checkpoint, victim) ||
        gc_check_index_block((const uint8_t *)out->checkpoint, active))
        return -1;
    return 0;
}

int k93_gc_finish_moves(struct k93_clean_update *out, uint32_t victim)
{
    return k93_gc_check_moves(out, victim, 0);
}

static int gc_release(struct k93_clean_update *out, uint32_t victim, int data)
{
    uint8_t *header, *stats;
    uint32_t used, free_stream, wear;
    uint32_t free_offset = data ? 36 : 40, used_offset = data ? 44 : 48;
    uint32_t statistics_offset = data ? 0x20 : 0x28;
    uint64_t free_blocks, collections;

    if (data ? k93_data_gc_finish_moves(out, victim) : k93_gc_finish_moves(out, victim))
        return -1;
    header = out->checkpoint[0];
    stats = out->checkpoint[3];
    used = read_le32(header + used_offset);
    free_stream = read_le32(header + free_offset);
    wear = read_le32(out->checkpoint[7] + 4 * victim);
    free_blocks = read_le64(stats + 0x50);
    collections = read_le64(stats + statistics_offset);
    if (used < 2 || used > 1952 || free_stream >= 1952 || free_blocks >= 1952 ||
        wear >= 0xfffffffeU)
        return -1;
    out->checkpoint[5][victim] = 0xff;
    store_le(out->checkpoint[6] + 2 * victim, 0, 2);
    store_le(header + used_offset, used - 1, 4);
    store_le(header + free_offset, free_stream + 1, 4);
    store_le(stats + 0x50, free_blocks + 1, 8);
    store_le(stats + statistics_offset, collections + 1, 8);
    set_wear(out, victim, wear + 1);
    return 0;
}

int k93_gc_release(struct k93_clean_update *out, uint32_t victim)
{
    return gc_release(out, victim, 0);
}

int k93_data_gc_release(struct k93_clean_update *out, uint32_t victim)
{
    return gc_release(out, victim, 1);
}

static int gc_index_source(struct k93_clean_update *out, uint32_t window, uint32_t token,
                           const uint8_t *record)
{
    if (!record || window >= 976 || window * 2048 >= 1985640 || token >= 1952 * 1024 ||
        token % 1024 == 1023 || read_le32(out->checkpoint[4] + 4 * window) != token ||
        record[8192] != 0x1e || read_le32(record + 8204) != window * 2048)
        return -1;
    return 0;
}

int k93_data_gc_move(struct k93_clean_update *out, uint32_t victim, uint32_t lpn,
                     uint32_t source_token, uint32_t index_token,
                     const uint8_t index_record[K93_CHECKPOINT_RECORD_BYTES],
                     const uint8_t source_record[K93_CHECKPOINT_RECORD_BYTES],
                     uint8_t dest_record[K93_CHECKPOINT_RECORD_BYTES])
{
    uint32_t block, slot, source_slot = source_token % 1024;
    uint8_t *seen, mask = 1U << (source_slot % 8);
    uint16_t from_live, to_live;
    uint64_t sequence, source_sequence;

    if (!out || !source_record || !dest_record || lpn >= 1985640 || victim >= 1952 ||
        source_token / 1024 != victim || source_slot >= 1023 ||
        out->checkpoint[5][victim] != 1 || source_record[8192] != 0 ||
        read_le32(source_record + 8204) != lpn ||
        gc_index_source(out, lpn / 2048, index_token, index_record) ||
        read_le32(index_record + 4 * (lpn % 2048)) != source_token)
        return -1;
    block = read_le32(out->checkpoint[0] + 12);
    slot = read_le16(out->checkpoint[0] + 0x6e);
    sequence = read_le64(out->checkpoint[0] + 16);
    source_sequence = read_le16(source_record + 8194) | (uint64_t)read_le32(source_record + 8196) << 16;
    seen = out->data.main + 4096 + source_slot / 8;
    if (block >= 1952 || out->checkpoint[5][block] != 4 || slot >= 1023 ||
        sequence >= 0xfffffffffffeULL || source_sequence >= sequence ||
        sequence != read_le64(out->checkpoint[0] + 28) || (*seen & mask) ||
        read_le32(out->checkpoint[1] + 4 * slot) != 0xffffffffU)
        return -1;
    from_live = read_le16(out->checkpoint[9] + 2 * victim);
    to_live = read_le16(out->checkpoint[9] + 2 * block);
    if (!from_live || to_live > slot)
        return -1;

    /* 13G36 0x80c978f8 leaves source spare byte 1 and bytes 8..15 intact. */
    memcpy(dest_record, source_record, K93_CHECKPOINT_RECORD_BYTES);
    store_le(dest_record + 8194, sequence, 6);
    out->data_token = block * 1024 + slot;
    store_le(out->data.main + 4 * slot, source_token, 4);
    *seen |= mask;
    store_le(out->checkpoint[1] + 4 * slot, lpn, 4);
    store_le(out->checkpoint[0] + 0x6e, slot + 1, 2);
    store_le(out->checkpoint[0] + 16, sequence + 1, 8);
    store_le(out->checkpoint[0] + 28, sequence + 1, 8);
    store_le(out->checkpoint[9] + 2 * victim, from_live - 1, 2);
    store_le(out->checkpoint[9] + 2 * block, to_live + 1, 2);
    return 0;
}

int k93_data_gc_index(struct k93_clean_update *out, uint32_t window, uint32_t index_token,
                      const uint8_t index_record[K93_CHECKPOINT_RECORD_BYTES],
                      const struct k93_data_move *moves, size_t count)
{
    uint32_t active, data_block, slot, replacement, offset, changes = 0;
    uint64_t sequence;
    size_t i;

    if (!out || !moves || !count || count > 1023 ||
        gc_index_source(out, window, index_token, index_record))
        return -1;
    active = read_le32(out->checkpoint[0] + 24);
    data_block = read_le32(out->checkpoint[0] + 12);
    slot = read_le16(out->checkpoint[0] + 0x70);
    sequence = read_le64(out->checkpoint[0] + 28);
    if (active >= 1952 || slot >= 1023 || out->checkpoint[5][active] != 0x20 ||
        sequence >= 0xfffffffffffeULL || read_le64(out->checkpoint[0] + 16) != sequence ||
        read_le32(out->checkpoint[2] + 4 * slot) != 0xffffffffU)
        return -1;
    replacement = active * 1024 + slot;
    if (!can_move(out->checkpoint[5], out->checkpoint[8], index_token, replacement, 0x40, 1))
        return -1;
    memcpy(out->index, index_record, 8192);
    for (i = 0; i < count; ++i) {
        const struct k93_data_move *move = &moves[i];
        uint32_t target_slot = move->target % 1024;

        if (move->lpn / 2048 != window)
            continue;
        offset = 4 * (move->lpn % 2048);
        if (move->lpn >= 1985640 || move->target / 1024 != data_block || target_slot >= 1023 ||
            move->source >= 1952 * 1024 || read_le32(out->index + offset) != move->source ||
            read_le32(out->data.main + 4 * target_slot) != move->source ||
            read_le32(out->checkpoint[1] + 4 * target_slot) != move->lpn)
            return -1;
        store_le(out->index + offset, move->target, 4);
        ++changes;
    }
    if (!changes)
        return -1;
    memset(out->index + 8192, 0, 16);
    out->index[8192] = 0x1e;
    store_le(out->index + 8194, sequence, 6);
    store_le(out->index + 8204, window * 2048, 4);
    out->index_token = replacement;
    store_le(out->checkpoint[4] + 4 * window, replacement, 4);
    if (4 * window >= 1952)
        store_le(out->checkpoint[5] + 4 * window, replacement, 4);
    store_le(out->checkpoint[2] + 4 * slot, window * 2048, 4);
    store_le(out->checkpoint[0] + 0x70, slot + 1, 2);
    store_le(out->checkpoint[0] + 16, sequence + 1, 8);
    store_le(out->checkpoint[0] + 28, sequence + 1, 8);
    move_count(out->checkpoint[8], index_token, replacement);
    for (i = 0; i < count; ++i)
        if (moves[i].lpn / 2048 == window)
            store_le(out->data.main + 4 * (moves[i].target % 1024), 0xffffffffU, 4);
    return 0;
}

int k93_data_gc_finish_moves(struct k93_clean_update *out, uint32_t victim)
{
    uint32_t slot, active;

    if (!out || victim >= 1952 || out->checkpoint[5][victim] != 1 ||
        read_le16(out->checkpoint[8] + 2 * victim) || read_le16(out->checkpoint[9] + 2 * victim))
        return -1;
    for (slot = 0; slot < 1023; ++slot)
        if (read_le32(out->data.main + 4 * slot) != 0xffffffffU)
            return -1;
    active = read_le32(out->checkpoint[0] + 24);
    if (active >= 1952 || out->checkpoint[5][active] != 0x20 ||
        gc_check_index_block((const uint8_t *)out->checkpoint, active))
        return -1;
    return 0;
}

/* Extend a single clean update within its original open data block and
 * index window. The staged index is programmed once, after every data page.
 * The already-built dirty marker and checkpoint generation are unchanged. */
int k93_extend_volume_update(const struct k93_vfl_map *map,
                             struct k93_clean_update *out, uint32_t lpn,
                             const uint8_t *bytes, struct k93_program_page *next)
{
    if (!out || !next || !bytes || !lpn || lpn >= 1985640)
        return -1;
    uint8_t *h = out->checkpoint[0], *stats = out->checkpoint[3];
    uint32_t block = read_le32(h + 12), slot = read_le16(h + 0x6e);
    uint32_t offset = (lpn % 2048) * 4;
    uint32_t from = read_le32(out->index + offset);
    uint64_t seq = read_le64(h + 16);
    uint32_t token;
    if (block >= 1952 || slot >= 1023 || !slot ||
        read_le32(out->index + 8204) != (lpn / 2048) * 2048 ||
        out->data_token / 1024 != block || out->data_token % 1024 >= slot ||
        out->checkpoint[5][block] != 4 ||
        read_le32(out->checkpoint[1]+4*slot) != 0xffffffffU ||
        seq != read_le64(h + 28) || seq < 4 || seq >= 0xfffffffffffeULL)
        return -1;
    token = block * 1024 + slot;
    /* The write cache holds unique logical pages. The current index points
     * into this transaction only if that LPN has already been staged. */
    if (from >= out->data_token && from < token)
        return -1;
    if (from == 0xffffffffU ? read_le16(out->checkpoint[9]+block*2) >= 1023 :
        !can_move(out->checkpoint[5],out->checkpoint[9],from,token,1,1))
        return -1;
    /* Prior terminal sequence is two ahead of the last data record. */
    if (k93_prepare_data_program(map, token, lpn, seq-2, 0, bytes, 8192, next))
        return -1;
    store_le(out->checkpoint[1]+4*slot,lpn,4);
    store_le(h+0x6e,slot+1,2);
    store_le(out->index+offset,token,4);
    store_le(out->index+8194,seq,6);
    store_le(h+16,seq+1,8);
    store_le(h+28,seq+1,8);
    store_le(stats+0x10,read_le64(stats+0x10)+1,8);
    if (from==0xffffffffU)
        store_le(stats+0x40,read_le64(stats+0x40)+1,8);
    move_count(out->checkpoint[9],from,token);
    return 0;
}

int k93_batch_next_index(const struct k93_vfl_map *map, struct k93_clean_update *out,
                         uint32_t lpn, uint32_t old_index, const uint8_t *source_index,
                         uint32_t data_token, uint32_t index_token,
                         const uint8_t *payload, struct k93_program_page *record)
{
    uint32_t window = lpn / 2048, data_slot = data_token % 1024, index_slot = index_token % 1024;
    uint8_t *h;
    uint64_t seq;
    if (!out || !record || !source_index || !payload || lpn >= 1985640 ||
        data_token / 1024 >= 1952 || index_token / 1024 >= 1952 ||
        data_slot >= 1023 || index_slot >= 1023 ||
        data_token / 1024 != out->data_token / 1024 || data_token <= out->data_token ||
        index_token / 1024 != out->index_token / 1024 || index_token <= out->index_token)
        return -1;
    h = out->checkpoint[0];
    seq = read_le64(h + 16);
    if (read_le64(h + 28) != seq || seq >= 0xfffffffffffbULL ||
        read_le32(h + 12) != data_token / 1024 || read_le16(h + 0x6e) != data_slot ||
        read_le32(h + 24) != index_token / 1024 || read_le16(h + 0x70) != index_slot ||
        out->checkpoint[5][data_token / 1024] != 4 || out->checkpoint[5][index_token / 1024] != 0x20 ||
        read_le32(out->checkpoint[1] + 4 * data_slot) != 0xffffffffU ||
        read_le32(out->checkpoint[2] + 4 * index_slot) != 0xffffffffU ||
        read_le32(out->checkpoint[4] + 4 * window) != old_index ||
        (old_index >= out->index_token && old_index < index_token) ||
        validate_source_index(old_index, window, source_index))
        return -1;
    if (stage_replacement(map, out, data_token, index_token, lpn, old_index,
                          source_index, payload, 8192, seq, 1, record))
        return -1;
    store_le(h + 0x6e, data_slot + 1, 2);
    store_le(h + 0x70, index_slot + 1, 2);
    return 0;
}
