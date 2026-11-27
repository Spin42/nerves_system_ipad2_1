/* SPDX-License-Identifier: GPL-2.0-only */
/* plan_cli IN MIB NAME UUIDHEX OUT: run the planner on four sectors in write
 * order (backup entries, backup header, primary header, primary entries) and
 * write the four planned sectors in the same order. For cross-checks. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../ios/partition/gpt_plan.h"
int main(int argc, char **argv)
{
    static unsigned char in[4][GPT_SECTOR];
    static struct gpt_plan plan;
    static const unsigned char linux_type[16] = {0xaf, 0x3d, 0xc6, 0x0f, 0x83, 0x84, 0x72, 0x47,
                                                 0x8e, 0x79, 0x3d, 0x69, 0xd8, 0x47, 0x7d, 0xe4};
    struct gpt_request request;
    FILE *f;
    if (argc != 6 || strlen(argv[4]) != 32)
        return 2;
    f = fopen(argv[1], "rb");
    if (!f || fread(in, 1, sizeof(in), f) != sizeof(in))
        return 1;
    fclose(f);
    request.sectors = strtoull(argv[2], NULL, 10) * (1 << 20) / GPT_SECTOR;
    request.name = argv[3];
    memcpy(request.type_guid, linux_type, 16);
    for (unsigned i = 0; i < 16; ++i)
        sscanf(argv[4] + 2 * i, "%2hhx", &request.unique_guid[i]);
    enum gpt_error error = gpt_plan_append(in[2], in[3], in[0], in[1], &request, &plan);
    if (error) {
        fprintf(stderr, "%s\n", gpt_error_text(error));
        return 3;
    }
    f = fopen(argv[5], "wb");
    if (!f || fwrite(plan.backup_entries, 1, GPT_SECTOR, f) != GPT_SECTOR ||
        fwrite(plan.backup_header, 1, GPT_SECTOR, f) != GPT_SECTOR ||
        fwrite(plan.primary_header, 1, GPT_SECTOR, f) != GPT_SECTOR ||
        fwrite(plan.primary_entries, 1, GPT_SECTOR, f) != GPT_SECTOR || fclose(f))
        return 1;
    return 0;
}
