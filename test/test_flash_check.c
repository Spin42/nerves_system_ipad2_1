/* SPDX-License-Identifier: GPL-2.0-only */
/* flash_check() against the supported profile: what iOS 9.3.5 reports on the
 * tested iPad2,1 passes; any other flash is refused, with the reason. */
#include <stdio.h>
#include <string.h>
#include "../ios/lib/flash_check.h"
#include "../ios/lib/flash_profile.h"

static int failures;

static void expect(const char *name, const char *have, int result, const char *why_part)
{
    char why[256];
    int r = flash_check(have, FLASH_PROFILE, why, sizeof(why));
    if (r != result || (why_part && !strstr(why, why_part))) {
        printf("FAIL %s: result %d, why \"%s\"\n", name, r, why);
        failures++;
    }
}

/* the profile with one line replaced (or removed when to is NULL) */
static void variant(char *out, size_t size, const char *from, const char *to)
{
    const char *at = strstr(FLASH_PROFILE, from);
    size_t head = (size_t)(at - FLASH_PROFILE), from_n = strlen(from);
    snprintf(out, size, "%.*s%s%s", (int)head, FLASH_PROFILE, to ? to : "", at + from_n);
}

int main(void)
{
    char have[FLASH_TEXT_MAX];
    /* iOS reports more than the profile, in its own order */
    snprintf(have, sizeof(have), "#page-sectors=16\ncontrollers[0].tWC=20\n%sbbt-format=10\nname=disk\n", FLASH_PROFILE);
    expect("the tested iPad", have, 0, NULL);

    /* another iPad2,1 package: 2064 blocks per CAU, firmware 010900P_R010000 */
    variant(have, sizeof(have), "controllers[0].blocks-per-cau=2048\n", "controllers[0].blocks-per-cau=2064\n");
    expect("2064 blocks per CAU", have, -1, "controllers[0].blocks-per-cau: iOS reports 2064, supported is 2048");
    variant(have, sizeof(have), "controllers[1].firmware-version=020076P\n",
            "controllers[1].firmware-version=010900P_R010000\n");
    expect("another firmware", have, -1, "controllers[1].firmware-version: iOS reports 010900P_R010000");
    variant(have, sizeof(have), "controllers.count=2\n", "controllers.count=1\n");
    expect("one controller", have, -1, "controllers.count");
    variant(have, sizeof(have), "#ce-blocks=4096\n", "#ce-blocks=8192\n");
    expect("a larger disk", have, -1, "#ce-blocks: iOS reports 8192");
    variant(have, sizeof(have), "#ce=2\n", "#ce=20\n");
    expect("a value that only starts the same", have, -1, "#ce: iOS reports 20");
    variant(have, sizeof(have), "controllers[1].page-size=8224\n", NULL);
    expect("a missing property", have, -1, "controllers[1].page-size: not reported by iOS");
    variant(have, sizeof(have), "ppn-device=true\n", "ppn-device=false\n");
    expect("raw NAND", have, -1, "ppn-device: iOS reports false");
    expect("nothing reported", "", -1, "not reported by iOS");

    if (failures)
        return 1;
    printf("flash_check: the tested flash passes; other packages, geometry and missing properties are refused\n");
    return 0;
}
