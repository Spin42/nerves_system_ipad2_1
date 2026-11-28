/* SPDX-License-Identifier: GPL-2.0-only */
/* The launcher's decisions on a disk image that fwup wrote:
 *   test_boot_flow DISK TEMPLATE OUT
 * reads the firmware environment, selects the slot, checks that slot's boot
 * image and writes the kernel container to OUT. Prints the slot and what was
 * decided, and writes the environment back as the helper would. */
#include "../ios/lib/bootimage.h"
#include "../ios/lib/img3.h"
#include "../ios/lib/slot.h"
#include "../ios/lib/uboot_env.h"
#include <openssl/sha.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned char env[UBOOT_ENV_SIZE];

int main(int argc, char **argv)
{
    static const char *const names[] = {"start", "trial", "reverted", "no-fallback", "none", "full"};
    unsigned char header[BOOT_IMAGE_HEADER], digest[32], *payload, *template_image, *out;
    char name[] = "?.ipad2_boot_block", slot = 0;
    unsigned long long offset;
    unsigned long length, template_size, size;
    enum slot_result decision;
    FILE *disk, *f;
    if (argc != 4 || !(disk = fopen(argv[1], "r+b")))
        return 2;
    if (fseek(disk, UBOOT_ENV_OFFSET, SEEK_SET) || fread(env, 1, sizeof(env), disk) != sizeof(env) ||
        !uboot_env_valid(env, sizeof(env)))
        return 3;
    decision = slot_select(env, sizeof(env), &slot);
    if (decision == SLOT_NONE || decision == SLOT_ENV_FULL)
        return 4;
    name[0] = slot;
    offset = boot_image_offset(uboot_env_get(env, sizeof(env), name));
    if (!offset || fseek(disk, (long)offset, SEEK_SET) || fread(header, 1, sizeof(header), disk) != sizeof(header) ||
        !(length = boot_image_length(header)) || !(payload = malloc(length)) ||
        fread(payload, 1, length, disk) != length)
        return 5;
    SHA256(payload, length, digest);
    if (!boot_image_digest_matches(header, digest))
        return 6;
    if (!(f = fopen(argv[2], "rb")))
        return 7;
    fseek(f, 0, SEEK_END);
    template_size = (unsigned long)ftell(f);
    rewind(f);
    template_image = malloc(template_size + 1);
    if (!template_image || fread(template_image, 1, template_size, f) != template_size)
        return 7;
    fclose(f);
    size = img3_wrapped_size(template_image, template_size, length);
    if (!size || !(out = malloc(size)) || img3_wrap(template_image, template_size, payload, length, out))
        return 8;
    if (!(f = fopen(argv[3], "wb")) || fwrite(out, 1, size, f) != size)
        return 9;
    fclose(f);
    if (fseek(disk, UBOOT_ENV_OFFSET, SEEK_SET) || fwrite(env, 1, sizeof(env), disk) != sizeof(env))
        return 10;
    fclose(disk);
    printf("%c %s\n", slot, names[decision]);
    free(payload);
    free(template_image);
    free(out);
    return 0;
}
