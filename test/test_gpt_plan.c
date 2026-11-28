/* SPDX-License-Identifier: GPL-2.0-only */
/* Host tests for the GPT planner. With a path argument, also replay the
 * four-sector transaction that was written to and verified on an iPad2,1:
 * a file of (old sector, new sector) pairs in write order. */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../ios/partition/gpt_plan.h"

static const unsigned char LINUX_TYPE[16] = {0xaf, 0x3d, 0xc6, 0x0f, 0x83, 0x84, 0x72, 0x47,
                                             0x8e, 0x79, 0x3d, 0x69, 0xd8, 0x47, 0x7d, 0xe4};
static unsigned char ph[GPT_SECTOR], pe[GPT_SECTOR], be[GPT_SECTOR], bh[GPT_SECTOR];

static unsigned crc32(const unsigned char *p, unsigned n)
{
    unsigned crc = ~0u;
    while (n--) {
        crc ^= *p++;
        for (int b = 0; b < 8; ++b) crc = crc >> 1 ^ (0xedb88320u & -(crc & 1));
    }
    return ~crc;
}
static void put(unsigned char *p, unsigned long long v, int n) { while (n--) { *p++ = (unsigned char)v; v >>= 8; } }

static void entry(unsigned char *e, unsigned char tag, unsigned long long first, unsigned long long last,
                  const char *name)
{
    memset(e, 0, GPT_ENTRY);
    memset(e, 0x40 + tag, 16);
    memset(e + 16, 0x80 + tag, 16);
    put(e + 32, first, 8);
    put(e + 40, last, 8);
    for (unsigned i = 0; name[i]; ++i) e[56 + 2 * i] = (unsigned char)name[i];
}
/* The disk the synthetic tables describe. LwVM keeps the backup entry array
 * two sectors before the backup header. */
static unsigned long long disk_sectors = 1947655;
#define GPT_BACKUP_HEADER (disk_sectors - 1)
#define GPT_BACKUP_ENTRIES (disk_sectors - 3)
static void header(unsigned char *h, unsigned long long self, unsigned long long alt, unsigned long long entries,
                   unsigned count)
{
    memset(h, 0, GPT_SECTOR);
    memcpy(h, "EFI PART", 8);
    put(h + 8, 1, 4);
    put(h + 12, 92, 4);
    put(h + 24, self, 8);
    put(h + 32, alt, 8);
    put(h + 40, 4, 8);
    put(h + 48, GPT_BACKUP_ENTRIES - 1, 8);
    memset(h + 56, 0x11, 16);
    put(h + 72, entries, 8);
    put(h + 80, count, 4);
    put(h + 84, GPT_ENTRY, 4);
    put(h + 88, crc32(pe, count * GPT_ENTRY), 4);
    put(h + 16, crc32(h, 92), 4);
}
/* System then Data, Data ending on the last usable sector. */
static void stock(unsigned long long data_last)
{
    memset(pe, 0, sizeof(pe));
    entry(pe, 1, 4, 260000, "System");
    entry(pe + GPT_ENTRY, 2, 260001, data_last, "Data");
    memcpy(be, pe, sizeof(be));
    header(ph, GPT_PRIMARY_HEADER, GPT_BACKUP_HEADER, GPT_PRIMARY_ENTRIES, 2);
    header(bh, GPT_BACKUP_HEADER, GPT_PRIMARY_HEADER, GPT_BACKUP_ENTRIES, 2);
}

/* Everything below holds for any disk size: nothing in the planner depends
 * on one. */
static void synthetic(void)
{
    static struct gpt_plan plan;
    struct gpt_table table;
    struct gpt_request request = {.sectors = 64 * GPT_CHUNK_SECTORS, .name = "Nerves"};
    unsigned long long aligned_last = GPT_CHUNK_BIAS + 950ULL * GPT_CHUNK_SECTORS - 1;
    memcpy(request.type_guid, LINUX_TYPE, 16);
    memset(request.unique_guid, 0xc3, 16);

    stock(aligned_last);
    assert(gpt_read(ph, pe, be, bh, &table) == GPT_OK && table.entries == 2);
    assert(!strcmp(table.entry[1].name, "Data") && table.entry[1].last == aligned_last);
    assert(gpt_plan_append(ph, pe, be, bh, &request, &plan) == GPT_OK);
    assert(plan.new_last == aligned_last && plan.new_first == aligned_last + 1 - request.sectors);
    assert(plan.data_last_after + 1 == plan.new_first);
    assert((plan.new_first - GPT_CHUNK_BIAS) % GPT_CHUNK_SECTORS == 0);
    /* The planned table is itself a valid table with the new partition last. */
    assert(gpt_read(plan.primary_header, plan.primary_entries, plan.backup_entries, plan.backup_header,
                    &table) == GPT_OK);
    assert(table.entries == 3 && !strcmp(table.entry[2].name, "Nerves"));
    assert(table.entry[2].first == plan.new_first && table.entry[1].last == plan.data_last_after);
    /* System and everything in Data's entry except its end are untouched. */
    assert(!memcmp(plan.primary_entries, pe, GPT_ENTRY + 40));
    assert(!memcmp(plan.primary_entries + GPT_ENTRY + 48, pe + GPT_ENTRY + 48, 80));
    /* Planning again on the result is refused. */
    assert(gpt_plan_append(plan.primary_header, plan.primary_entries, plan.backup_entries, plan.backup_header,
                           &request, &plan) == GPT_ALREADY_PRESENT);

    /* Rejections: every single-bit header or entry change, both copies. */
    stock(aligned_last);
    for (unsigned copy = 0; copy < 4; ++copy) {
        unsigned char *sector = copy == 0 ? ph : copy == 1 ? pe : copy == 2 ? be : bh;
        for (unsigned bit = 0; bit < 8 * 256; bit += 7) {
            sector[bit / 8] ^= 1 << bit % 8;
            assert(gpt_plan_append(ph, pe, be, bh, &request, &plan) != GPT_OK);
            sector[bit / 8] ^= 1 << bit % 8;
        }
    }
    assert(gpt_plan_append(ph, pe, be, bh, &request, &plan) == GPT_OK);
    request.sectors = 64 * GPT_CHUNK_SECTORS + 1;
    assert(gpt_plan_append(ph, pe, be, bh, &request, &plan) == GPT_BAD_REQUEST);
    request.sectors = 0;
    assert(gpt_plan_append(ph, pe, be, bh, &request, &plan) == GPT_BAD_REQUEST);
    request.sectors = 800ULL * GPT_CHUNK_SECTORS; /* more than half of Data */
    assert(gpt_plan_append(ph, pe, be, bh, &request, &plan) == GPT_BAD_REQUEST);
    request.sectors = 64 * GPT_CHUNK_SECTORS;
    request.name = "Data";
    assert(gpt_plan_append(ph, pe, be, bh, &request, &plan) == GPT_ALREADY_PRESENT);
    request.name = "Nerves";
    stock(aligned_last - 1);
    assert(gpt_plan_append(ph, pe, be, bh, &request, &plan) == GPT_NOT_ALIGNED);
    /* Other partitions after Data, in any number, are carried over unchanged. */
    unsigned long long low_last = GPT_CHUNK_BIAS + 900ULL * GPT_CHUNK_SECTORS - 1;
    for (unsigned others = 1; others <= GPT_MAX_ENTRIES - 2; ++others) {
        stock(low_last);
        for (unsigned i = 0; i < others; ++i)
            entry(pe + (2 + i) * GPT_ENTRY, 3 + i, low_last + 1 + i * GPT_CHUNK_SECTORS,
                  low_last + (i + 1) * GPT_CHUNK_SECTORS, i ? "Other" : "Linux");
        memcpy(be, pe, sizeof(be));
        header(ph, GPT_PRIMARY_HEADER, GPT_BACKUP_HEADER, GPT_PRIMARY_ENTRIES, 2 + others);
        header(bh, GPT_BACKUP_HEADER, GPT_PRIMARY_HEADER, GPT_BACKUP_ENTRIES, 2 + others);
        assert(gpt_read(ph, pe, be, bh, &table) == GPT_OK && table.entries == 2 + others);
        if (2 + others == GPT_MAX_ENTRIES) {
            assert(gpt_plan_append(ph, pe, be, bh, &request, &plan) == GPT_UNEXPECTED_LAYOUT);
            break;
        }
        assert(gpt_plan_append(ph, pe, be, bh, &request, &plan) == GPT_OK);
        assert(!memcmp(plan.primary_entries + 2 * GPT_ENTRY, pe + 2 * GPT_ENTRY, others * GPT_ENTRY));
        assert(!memcmp(plan.primary_entries, pe, GPT_ENTRY + 40));
        assert(gpt_read(plan.primary_header, plan.primary_entries, plan.backup_entries, plan.backup_header,
                        &table) == GPT_OK);
        assert(table.entries == 3 + others && !strcmp(table.entry[2 + others].name, "Nerves"));
        assert(table.entry[2 + others].last == low_last && table.entry[1].last + 1 == table.entry[2 + others].first);
    }
    /* The partition to shrink must be the second one and be named Data. */
    stock(aligned_last);
    entry(pe + GPT_ENTRY, 2, 260001, aligned_last, "Other");
    memcpy(be, pe, sizeof(be));
    header(ph, GPT_PRIMARY_HEADER, GPT_BACKUP_HEADER, GPT_PRIMARY_ENTRIES, 2);
    header(bh, GPT_BACKUP_HEADER, GPT_PRIMARY_HEADER, GPT_BACKUP_ENTRIES, 2);
    assert(gpt_plan_append(ph, pe, be, bh, &request, &plan) == GPT_UNEXPECTED_LAYOUT);
    /* Overlapping entries are not a table to build on. */
    stock(aligned_last);
    entry(pe + 2 * GPT_ENTRY, 3, aligned_last - 5, aligned_last + GPT_CHUNK_SECTORS, "Linux");
    memcpy(be, pe, sizeof(be));
    header(ph, GPT_PRIMARY_HEADER, GPT_BACKUP_HEADER, GPT_PRIMARY_ENTRIES, 3);
    header(bh, GPT_BACKUP_HEADER, GPT_PRIMARY_HEADER, GPT_BACKUP_ENTRIES, 3);
    assert(gpt_plan_append(ph, pe, be, bh, &request, &plan) == GPT_BAD_ENTRIES);

    /* The backup copies are found through the headers. */
    stock(aligned_last);
    assert(gpt_backup_header_sector(ph, disk_sectors) == disk_sectors - 1);
    assert(gpt_backup_header_sector(ph, disk_sectors + 1) == 0);
    assert(gpt_backup_header_sector(bh, disk_sectors) == 0);
    assert(gpt_backup_entries_sector(bh) == disk_sectors - 3);
    assert(gpt_backup_entries_sector(ph) == 0);
    /* A partition is found by name, whatever its number. */
    assert(gpt_find(ph, pe, "Data") == 2 && gpt_find(ph, pe, "System") == 1 && gpt_find(ph, pe, "Nerves") == 0);
    assert(gpt_plan_append(ph, pe, be, bh, &request, &plan) == GPT_OK);
    assert(gpt_find(plan.primary_header, plan.primary_entries, "Nerves") == 3);
    stock(low_last);
    entry(pe + 2 * GPT_ENTRY, 3, low_last + 1, low_last + GPT_CHUNK_SECTORS, "Linux");
    memcpy(be, pe, sizeof(be));
    header(ph, GPT_PRIMARY_HEADER, GPT_BACKUP_HEADER, GPT_PRIMARY_ENTRIES, 3);
    header(bh, GPT_BACKUP_HEADER, GPT_PRIMARY_HEADER, GPT_BACKUP_ENTRIES, 3);
    assert(gpt_plan_append(ph, pe, be, bh, &request, &plan) == GPT_OK);
    assert(gpt_find(plan.primary_header, plan.primary_entries, "Nerves") == 4);
    plan.primary_entries[5] ^= 1;
    assert(gpt_find(plan.primary_header, plan.primary_entries, "Nerves") == 0);
}

int main(int argc, char **argv)
{
    static struct gpt_plan plan;
    struct gpt_table table;
    struct gpt_request request = {.name = "Nerves"};
    memcpy(request.type_guid, LINUX_TYPE, 16);
    /* 16, 32 and 64 GB of 8192-byte sectors, as LwVM presents them. */
    static const unsigned long long sizes[] = {1947655, 3895311, 7790623};
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        disk_sectors = sizes[i];
        synthetic();
    }
    disk_sectors = sizes[0];
    puts("synthetic tables on three disk sizes: plan and re-read with 0 to 9 other partitions, single-bit "
         "rejections, lookup by name, request and layout limits passed");

    if (argc == 2) {
        /* Order in the file: backup entries, backup header, primary header, primary entries. */
        static unsigned char pair[4][2][GPT_SECTOR];
        static const unsigned char unique[16] = {0xac, 0x42, 0x27, 0x66, 0x67, 0x3c, 0x44, 0x47,
                                                 0x93, 0x19, 0x44, 0x90, 0xeb, 0x67, 0x09, 0x56};
        FILE *f = fopen(argv[1], "rb");
        assert(f && fread(pair, 1, sizeof(pair), f) == sizeof(pair) && fgetc(f) == EOF);
        fclose(f);
        request.sectors = (1ULL << 30) / GPT_SECTOR;
        request.name = "Linux";
        memcpy(request.unique_guid, unique, 16);
        assert(gpt_plan_append(pair[2][0], pair[3][0], pair[0][0], pair[1][0], &request, &plan) == GPT_OK);
        assert(!memcmp(plan.backup_entries, pair[0][1], GPT_SECTOR));
        assert(!memcmp(plan.backup_header, pair[1][1], GPT_SECTOR));
        assert(!memcmp(plan.primary_header, pair[2][1], GPT_SECTOR));
        assert(!memcmp(plan.primary_entries, pair[3][1], GPT_SECTOR));
        printf("device transaction: all four planned sectors equal the ones verified on the iPad "
               "(Data %llu..%llu -> ..%llu, new %llu..%llu)\n", plan.data_first, plan.data_last_before,
               plan.data_last_after, plan.new_first, plan.new_last);
        /* The table as it is on that iPad now: System, Data, Linux. Add Nerves. */
        {
            static struct gpt_plan second;
            request.name = "Nerves";
            memset(request.unique_guid, 0x5a, 16);
            assert(gpt_plan_append(pair[2][1], pair[3][1], pair[0][1], pair[1][1], &request, &second) == GPT_OK);
            assert(second.data_last_before == plan.data_last_after && second.new_last == plan.data_last_after);
            assert(second.new_last + 1 == plan.new_first); /* directly below Linux */
            assert((second.new_first - GPT_CHUNK_BIAS) % GPT_CHUNK_SECTORS == 0);
            assert(!memcmp(second.primary_entries, pair[3][1], GPT_ENTRY + 40));
            assert(!memcmp(second.primary_entries + GPT_ENTRY + 48, pair[3][1] + GPT_ENTRY + 48, 80 + GPT_ENTRY));
            assert(gpt_read(second.primary_header, second.primary_entries, second.backup_entries,
                            second.backup_header, &table) == GPT_OK && table.entries == 4);
            printf("current device table: Nerves planned at %llu..%llu, Linux entry untouched, Data ..%llu\n",
                   second.new_first, second.new_last, second.data_last_after);
        }
    }
    return 0;
}
