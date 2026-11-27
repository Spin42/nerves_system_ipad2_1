/* SPDX-License-Identifier: GPL-2.0-only */
/* nerves-serial: give the Nerves firmware the iPad's serial number.
 *
 * Linux on this iPad has no source for the serial number, so iOS writes it
 * into the firmware environment of the Nerves disk as nerves_serial_number.
 * An environment that already has the variable, or a disk without firmware,
 * is left as it is. Run as root; takes no arguments.
 *
 * Exit status: 0 written or already present, 3 no firmware environment yet,
 * 10 unsupported device, 11 no Nerves partition, 12 no serial number,
 * 13 read or write error. */
#include "gpt_plan.h"
#include "uboot_env.h"

extern int open(const char *, int, ...), close(int), fsync(int);
extern long pread(int, void *, unsigned long, long long), pwrite(int, const void *, unsigned long, long long);
extern int sysctlbyname(const char *, void *, unsigned long *, void *, unsigned long);
extern int printf(const char *, ...), strcmp(const char *, const char *);
extern int memcmp(const void *, const void *, unsigned long);
extern void *IOServiceMatching(const char *);
extern unsigned IOServiceGetMatchingService(unsigned, void *);
extern void *IORegistryEntryCreateCFProperty(unsigned, void *, void *, unsigned);
extern int IOObjectRelease(unsigned);
extern void *CFStringCreateWithCString(void *, const char *, unsigned);
extern unsigned long CFGetTypeID(void *), CFStringGetTypeID(void);
extern unsigned char CFStringGetCString(void *, char *, long, unsigned);
extern void CFRelease(void *);

#define DISK "/dev/rdisk0s1"
#define PARTITION_NAME "Nerves"
#define VARIABLE "nerves_serial_number"
#define UTF8 0x08000100U

static const unsigned long long SECTORS[4] = {GPT_PRIMARY_HEADER, GPT_PRIMARY_ENTRIES, GPT_BACKUP_ENTRIES,
                                              GPT_BACKUP_HEADER};
static unsigned char gpt[4][GPT_SECTOR], env[UBOOT_ENV_SIZE], check[UBOOT_ENV_SIZE];

/* 0 if absent, else the number N of /dev/rdisk0s1sN. */
static unsigned nerves_partition(void)
{
    struct gpt_table table;
    int fd = open(DISK, 0);
    unsigned i, found = 0;
    if (fd < 0)
        return 0;
    for (i = 0; i < 4; ++i)
        if (pread(fd, gpt[i], GPT_SECTOR, (long long)(SECTORS[i] * GPT_SECTOR)) != GPT_SECTOR)
            break;
    close(fd);
    if (i != 4 || gpt_read(gpt[0], gpt[1], gpt[2], gpt[3], &table) != GPT_OK)
        return 0;
    for (i = 0; i < table.entries; ++i)
        if (!strcmp(table.entry[i].name, PARTITION_NAME))
            found = i + 1;
    return found;
}

static int serial_number(char *serial, long size)
{
    unsigned service = IOServiceGetMatchingService(0, IOServiceMatching("IOPlatformExpertDevice"));
    void *key = CFStringCreateWithCString(0, "IOPlatformSerialNumber", UTF8);
    void *value = service && key ? IORegistryEntryCreateCFProperty(service, key, 0, 0) : 0;
    int ok = value && CFGetTypeID(value) == CFStringGetTypeID() && CFStringGetCString(value, serial, size, UTF8);
    long n = 0;
    if (value)
        CFRelease(value);
    if (key)
        CFRelease(key);
    if (service)
        IOObjectRelease(service);
    if (!ok)
        return 0;
    for (; serial[n]; ++n)
        if (!((serial[n] >= '0' && serial[n] <= '9') || (serial[n] >= 'A' && serial[n] <= 'Z')))
            return 0;
    return n >= 8;
}

int main(void)
{
    char model[32] = {0}, build[32] = {0}, serial[32] = {0}, node[] = DISK "s00";
    unsigned long ml = sizeof(model) - 1, bl = sizeof(build) - 1;
    unsigned partition;
    int fd, status = 13;

    if (sysctlbyname("hw.machine", model, &ml, 0, 0) || sysctlbyname("kern.osversion", build, &bl, 0, 0) ||
        strcmp(model, "iPad2,1") || strcmp(build, "13G36")) {
        printf("unsupported: only iPad2,1 on iOS 9.3.5 (13G36) is supported\n");
        return 10;
    }
    partition = nerves_partition();
    if (!partition || partition > 12) {
        printf("no Nerves partition\n");
        return 11;
    }
    if (partition < 10) {
        node[sizeof(node) - 3] = (char)('0' + partition);
        node[sizeof(node) - 2] = 0;
    } else {
        node[sizeof(node) - 3] = '1';
        node[sizeof(node) - 2] = (char)('0' + partition - 10);
    }
    if (!serial_number(serial, sizeof(serial))) {
        printf("iOS did not report a serial number\n");
        return 12;
    }
    fd = open(node, 2);
    if (fd < 0 || pread(fd, env, sizeof(env), UBOOT_ENV_OFFSET) != (long)sizeof(env)) {
        printf("cannot read the firmware environment on %s\n", node);
    } else if (!uboot_env_valid(env, sizeof(env))) {
        printf("no firmware environment on %s yet\n", node);
        status = 3;
    } else if (uboot_env_get(env, sizeof(env), VARIABLE)) {
        printf("the serial number is already set\n");
        status = 0;
    } else if (uboot_env_add(env, sizeof(env), VARIABLE, serial)) {
        printf("the firmware environment is full\n");
    } else if (pwrite(fd, env, sizeof(env), UBOOT_ENV_OFFSET) != (long)sizeof(env) || fsync(fd) ||
               pread(fd, check, sizeof(check), UBOOT_ENV_OFFSET) != (long)sizeof(check) ||
               memcmp(env, check, sizeof(env))) {
        printf("writing the firmware environment on %s failed\n", node);
    } else {
        printf("serial number written to the firmware environment\n");
        status = 0;
    }
    if (fd >= 0)
        close(fd);
    return status;
}
