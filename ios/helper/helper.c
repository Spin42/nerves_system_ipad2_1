/* SPDX-License-Identifier: GPL-2.0-only */
/* Root helper of the Nerves launcher for iPad2,1 on iOS 9.3.5 (13G36): the
 * boot loader's decisions, taken on iOS.
 *
 *   check  report what "boot" would do; writes nothing
 *   boot   choose the firmware slot, put its kernel where iBEC loads it,
 *          schedule wakes and hand over to kloader
 *   flash  print the flash as iOS reports it, and whether it is supported
 *
 * Before it opens any disk, the helper checks that the flash is the one this
 * system supports (ios/lib/flash_profile.h): on any other it stops, having
 * written nothing.
 *
 * The Nerves disk carries a firmware environment and, per slot, a boot image
 * (kernel, device tree and initramfs, see boot/make-boot-image.py). This
 * program reads both from the Nerves partition, applies the trial-and-revert
 * rule (ios/lib/slot.h), wraps the active slot's image in an img3 and stores
 * it as /kernelcache when that file differs. It also gives the firmware the
 * iPad's serial number, which Linux cannot read here.
 *
 * Exit status of check: 0 ready, 10 ready after installing the slot's kernel
 * (about a minute longer), 77 unsupported flash, 80 no firmware installed,
 * anything else an error.
 * Installed setuid root; accepts nothing else. */
#include "bootimage.h"
#include "flash_check.h"
#include "flash_profile.h"
#include "gpt_plan.h"
#include "img3.h"
#include "slot.h"
#include "uboot_env.h"

typedef __SIZE_TYPE__ size_t;
typedef unsigned int uint32_t;
extern void *malloc(size_t);
extern void free(void *);
extern int memcmp(const void *, const void *, size_t);
extern void *memcpy(void *, const void *, size_t);
extern int strcmp(const char *, const char *);
extern unsigned char *CC_SHA256(const void *, uint32_t, unsigned char *);
extern int sysctlbyname(const char *, void *, size_t *, void *, size_t);
extern int setgid(unsigned int), setuid(unsigned int), getuid(void);
extern int open(const char *, int, ...), close(int), dup2(int, int), fsync(int);
extern long read(int, void *, size_t), write(int, const void *, size_t);
extern long pread(int, void *, size_t, long long), pwrite(int, const void *, size_t, long long);
extern long long lseek(int, long long, int);
extern int rename(const char *, const char *), unlink(const char *);
extern int fork(void), setsid(void), waitpid(int, int *, int);
extern unsigned sleep(unsigned);
extern void (*signal(int, void (*)(int)))(int);
extern void sync(void);
extern int execve(const char *, char *const[], char *const[]);
extern int printf(const char *, ...);
extern void _exit(int);
extern void *CFDateCreate(void *, double);
extern double CFAbsoluteTimeGetCurrent(void);
extern void *CFStringCreateWithCString(void *, const char *, unsigned);
extern unsigned long CFGetTypeID(void *), CFStringGetTypeID(void);
extern unsigned char CFStringGetCString(void *, char *, long, unsigned);
extern void CFRelease(void *);
extern int IOPMSchedulePowerEvent(void *, void *, void *);
extern void *IOServiceMatching(const char *);
extern unsigned IOServiceGetMatchingService(unsigned, void *);
extern void *IORegistryEntryCreateCFProperty(unsigned, void *, void *, unsigned);
extern int IOObjectRelease(unsigned);

#define FILES "/usr/local/nerves-ipad2/"
#define DISK "/dev/rdisk0s1"
#define KERNELCACHE "/kernelcache"
#define UTF8 0x08000100U
#define O_RDWR 2
#define O_WRONLY_CREAT_TRUNC (0x0001 | 0x0200 | 0x0400)
/* iBEC reads the System volume without replaying its journal, so a new
 * kernel is given this long to reach its place before it is trusted. */
#define SETTLE_SECONDS 40

struct asset { const char *path; size_t length; unsigned char digest[32]; };
#include "assets.h"

static unsigned char gpt[2][GPT_SECTOR], env[UBOOT_ENV_SIZE], env_before[UBOOT_ENV_SIZE];

static unsigned char *read_file(const char *path, size_t *size)
{
    int fd = open(path, 0);
    long long length;
    unsigned char *data;
    if (fd < 0)
        return 0;
    length = lseek(fd, 0, 2);
    if (length < 0 || length > (64LL << 20) || lseek(fd, 0, 0) || !(data = malloc((size_t)length + 1))) {
        close(fd);
        return 0;
    }
    if (read(fd, data, (size_t)length) != length) {
        free(data);
        close(fd);
        return 0;
    }
    close(fd);
    *size = (size_t)length;
    return data;
}

/* The device, and the files of this package that iBEC and kloader use. */
static int verify(void)
{
    char model[32] = {0}, build[32] = {0};
    size_t ml = sizeof(model) - 1, bl = sizeof(build) - 1;
    if (sysctlbyname("hw.machine", model, &ml, 0, 0) || sysctlbyname("kern.osversion", build, &bl, 0, 0))
        return 1;
    if (strcmp(model, "iPad2,1") || strcmp(build, "13G36"))
        return 2;
    for (size_t i = 0; i < sizeof(assets) / sizeof(assets[0]); i++) {
        unsigned char digest[32];
        size_t n = 0;
        unsigned char *data = read_file(assets[i].path, &n);
        if (!data)
            return 3;
        CC_SHA256(data, (uint32_t)n, digest);
        free(data);
        if (n != assets[i].length || memcmp(digest, assets[i].digest, 32))
            return 4;
    }
    return 0;
}

/* The Nerves partition, opened for reading and writing, or -1. It is found
 * by name in the partition table, wherever it is on this iPad's disk. */
static int open_nerves(void)
{
    char node[] = DISK "s00";
    unsigned number;
    int fd = open(DISK, 0), ok;
    if (fd < 0)
        return -1;
    ok = pread(fd, gpt[0], GPT_SECTOR, (long long)(GPT_PRIMARY_HEADER * GPT_SECTOR)) == GPT_SECTOR &&
         pread(fd, gpt[1], GPT_SECTOR, (long long)(GPT_PRIMARY_ENTRIES * GPT_SECTOR)) == GPT_SECTOR;
    close(fd);
    number = ok ? gpt_find(gpt[0], gpt[1], "Nerves") : 0;
    if (!number)
        return -1;
    if (number < 10) {
        node[sizeof(node) - 3] = (char)('0' + number);
        node[sizeof(node) - 2] = 0;
    } else {
        node[sizeof(node) - 3] = '1';
        node[sizeof(node) - 2] = (char)('0' + number - 10);
    }
    return open(node, O_RDWR);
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

/* The slot's boot image, checked against its header; the payload starts
 * BOOT_IMAGE_HEADER bytes in. */
static unsigned char *boot_image(int disk, char slot, size_t *size)
{
    char name[] = "?.ipad2_boot_block";
    unsigned long long offset;
    unsigned char *image, digest[32];
    size_t length, total;
    name[0] = slot;
    offset = boot_image_offset(uboot_env_get(env, sizeof(env), name));
    /* The raw device reads whole sectors at sector boundaries. */
    if (!offset || offset % GPT_SECTOR || !(image = malloc(GPT_SECTOR)))
        return 0;
    length = pread(disk, image, GPT_SECTOR, (long long)offset) == GPT_SECTOR ? boot_image_length(image) : 0;
    free(image);
    if (!length)
        return 0;
    total = (BOOT_IMAGE_HEADER + length + GPT_SECTOR - 1) / GPT_SECTOR * GPT_SECTOR;
    if (!(image = malloc(total)))
        return 0;
    if (pread(disk, image, total, (long long)offset) != (long)total) {
        free(image);
        return 0;
    }
    CC_SHA256(image + BOOT_IMAGE_HEADER, (uint32_t)length, digest);
    if (!boot_image_digest_matches(image, digest)) {
        free(image);
        return 0;
    }
    *size = length;
    return image;
}

static int same_file(const char *path, const unsigned char *data, size_t size)
{
    size_t n = 0;
    unsigned char *current = read_file(path, &n);
    int same = current && n == size && !memcmp(current, data, size);
    free(current);
    return same;
}

/* The SHA-256 of the kernel container this helper put in place, in hex, so
 * that removing the package deletes /kernelcache only while it is still ours. */
static void record_kernelcache(const unsigned char *data, size_t size)
{
    static const char hex[] = "0123456789abcdef";
    unsigned char digest[32];
    char text[65];
    int fd;
    CC_SHA256(data, (uint32_t)size, digest);
    for (int i = 0; i < 32; ++i) {
        text[2 * i] = hex[digest[i] >> 4];
        text[2 * i + 1] = hex[digest[i] & 15];
    }
    text[64] = '\n';
    fd = open(FILES "kernelcache.sha256", O_WRONLY_CREAT_TRUNC, 0644);
    if (fd < 0)
        return;
    if (write(fd, text, sizeof(text)) == (long)sizeof(text))
        fsync(fd);
    close(fd);
}

static int install_kernelcache(const unsigned char *data, size_t size)
{
    int fd = open(KERNELCACHE ".new", O_WRONLY_CREAT_TRUNC, 0644);
    if (fd < 0)
        return -1;
    if (write(fd, data, size) != (long)size || fsync(fd)) {
        close(fd);
        unlink(KERNELCACHE ".new");
        return -1;
    }
    close(fd);
    if (rename(KERNELCACHE ".new", KERNELCACHE))
        return -1;
    sync();
    sleep(SETTLE_SECONDS);
    sync();
    return same_file(KERNELCACHE, data, size) ? 0 : -1;
}

/* kloader takes over on the first wake after it puts the system to sleep, and
 * requests sleep again if a wake arrives early. Spaced RTC wakes replace the
 * Home press; Home still works if none of them lands. */
static int schedule_wakes(void)
{
    static const unsigned char after[] = {12, 18, 25, 35, 50, 70, 100, 140};
    void *type = CFStringCreateWithCString(0, "wake", UTF8);
    void *id = CFStringCreateWithCString(0, "local.nerves.ipad2", UTF8);
    double now = CFAbsoluteTimeGetCurrent();
    int scheduled = 0;
    if (!type || !id)
        return 0;
    for (size_t i = 0; i < sizeof(after); i++) {
        void *when = CFDateCreate(0, now + after[i]);
        if (when && !IOPMSchedulePowerEvent(when, id, type))
            scheduled++;
    }
    return scheduled;
}

static char flash_text[FLASH_TEXT_MAX];

/* 1 when iOS reports the supported flash; else 0, with the reason printed */
static int flash_supported(void)
{
    char why[256];
    if (flash_read(flash_text, sizeof(flash_text))) {
        printf("iOS does not describe its flash (no IOFlashStorageDevice); nothing was done.\n");
        return 0;
    }
    if (flash_check(flash_text, FLASH_PROFILE, why, sizeof(why))) {
        printf("This iPad's flash is not the one this system supports; nothing was done.\n%s\n", why);
        return 0;
    }
    return 1;
}

int main(int argc, char **argv)
{
    char serial[32] = {0}, slot = 0;
    unsigned char *image, *template_image, *kernelcache;
    size_t image_size = 0, template_size = 0, kernelcache_size;
    enum slot_result decision;
    int booting, disk, error, kernel_in_place, child, log, input;

    if (argc != 2 || (strcmp(argv[1], "check") && strcmp(argv[1], "boot") && strcmp(argv[1], "flash")))
        return 64;
    if (!strcmp(argv[1], "flash")) {
        int ok = flash_supported();
        printf("%s%s", flash_text, ok ? "Supported.\n" : "");
        return ok ? 0 : 77;
    }
    booting = !strcmp(argv[1], "boot");
    if (setgid(0) || setuid(0) || getuid() != 0)
        return 65;
    error = verify();
    if (error) {
        printf("This is not a supported iPad, or the Nerves package is damaged (%d).\n", error);
        return 70 + error;
    }
    if (!flash_supported())
        return 77;
    disk = open_nerves();
    if (disk < 0) {
        printf("There is no Nerves partition. Reinstall the package and restart the iPad.\n");
        return 75;
    }
    if (pread(disk, env, sizeof(env), UBOOT_ENV_OFFSET) != (long)sizeof(env)) {
        printf("The Nerves disk cannot be read.\n");
        return 76;
    }
    if (!uboot_env_valid(env, sizeof(env))) {
        printf("No firmware is installed on the Nerves disk.\n");
        return 80;
    }
    memcpy(env_before, env, sizeof(env));
    if (!uboot_env_get(env, sizeof(env), "nerves_serial_number") && serial_number(serial, sizeof(serial)))
        uboot_env_set(env, sizeof(env), "nerves_serial_number", serial);
    decision = slot_select(env, sizeof(env), &slot);
    switch (decision) {
    case SLOT_NONE:
        printf("The firmware environment names no slot to start.\n");
        return 81;
    case SLOT_ENV_FULL:
        printf("The firmware environment is full.\n");
        return 82;
    case SLOT_START:
        printf("Slot %c.\n", slot);
        break;
    case SLOT_START_TRIAL:
        printf("Slot %c, on its trial start after an upgrade.\n", slot);
        break;
    case SLOT_REVERTED:
        printf("The upgraded slot did not validate itself; back to slot %c.\n", slot);
        break;
    case SLOT_NO_FALLBACK:
        printf("Slot %c did not validate itself and there is no other firmware; starting it again.\n", slot);
        break;
    }
    image = boot_image(disk, slot, &image_size);
    if (!image) {
        printf("Slot %c has no valid boot image.\n", slot);
        return 83;
    }
    template_image = read_file(FILES "kernelcache.template", &template_size);
    kernelcache_size = template_image ? img3_wrapped_size(template_image, template_size, image_size) : 0;
    kernelcache = kernelcache_size ? malloc(kernelcache_size) : 0;
    if (!kernelcache ||
        img3_wrap(template_image, template_size, image + BOOT_IMAGE_HEADER, image_size, kernelcache)) {
        printf("The kernel container could not be built.\n");
        return 84;
    }
    free(image);
    free(template_image);
    kernel_in_place = same_file(KERNELCACHE, kernelcache, kernelcache_size);
    if (!booting) {
        printf(kernel_in_place ? "Ready.\n" : "Ready; this slot's kernel is installed first, about a minute.\n");
        return kernel_in_place ? 0 : 10;
    }

    child = fork();
    if (child < 0)
        return 66;
    if (child > 0)
        return 0;
    if (setsid() < 0)
        _exit(67);
    signal(1, (void (*)(int))1);
    signal(13, (void (*)(int))1);
    log = open("/var/log/nerves-ipad2.log", 0x0001 | 0x0008 | 0x0200, 0600);
    input = open("/dev/null", 0);
    if (log < 0 || input < 0)
        _exit(68);
    dup2(input, 0);
    dup2(log, 1);
    dup2(log, 2);
    if (input > 2)
        close(input);
    if (log > 2)
        close(log);
    printf("Starting slot %c.\n", slot);
    if (memcmp(env, env_before, sizeof(env))) {
        if (pwrite(disk, env, sizeof(env), UBOOT_ENV_OFFSET) != (long)sizeof(env) || fsync(disk) ||
            pread(disk, env_before, sizeof(env_before), UBOOT_ENV_OFFSET) != (long)sizeof(env_before) ||
            memcmp(env, env_before, sizeof(env))) {
            printf("The firmware environment could not be written.\n");
            _exit(85);
        }
    }
    close(disk);
    if (!kernel_in_place) {
        printf("Installing the kernel of slot %c.\n", slot);
        if (install_kernelcache(kernelcache, kernelcache_size)) {
            printf("The kernel could not be installed.\n");
            _exit(86);
        }
    }
    record_kernelcache(kernelcache, kernelcache_size);
    printf(schedule_wakes() ? "Wake timers scheduled.\n"
                            : "No wake timer scheduled; press Home after the screen goes dark.\n");
    sync();
    sync();
    {
        char *args[] = {FILES "kloader", FILES "iBEC.upgrade", 0};
        char *environment[] = {"PATH=/usr/bin:/bin:/usr/sbin:/sbin", 0};
        execve(args[0], args, environment);
    }
    _exit(69);
}
