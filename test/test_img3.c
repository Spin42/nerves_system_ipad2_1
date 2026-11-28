/* SPDX-License-Identifier: GPL-2.0-only */
/* Host test of img3 wrapping: test_img3 TEMPLATE PAYLOAD OUT writes the
 * container, which scripts/test compares with the reference packer. Without
 * arguments, checks that malformed templates are refused. */
#include "../ios/lib/img3.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static unsigned char *slurp(const char *path, unsigned long *size)
{
    FILE *f = fopen(path, "rb");
    unsigned char *data;
    assert(f);
    fseek(f, 0, SEEK_END);
    *size = (unsigned long)ftell(f);
    rewind(f);
    data = malloc(*size + 1);
    assert(data && fread(data, 1, *size, f) == *size);
    fclose(f);
    return data;
}

int main(int argc, char **argv)
{
    if (argc == 4) {
        unsigned long ts, ps, size;
        unsigned char *t = slurp(argv[1], &ts), *p = slurp(argv[2], &ps), *out;
        FILE *f;
        size = img3_wrapped_size(t, ts, ps);
        assert(size);
        out = malloc(size);
        assert(out && !img3_wrap(t, ts, p, ps, out));
        f = fopen(argv[3], "wb");
        assert(f && fwrite(out, 1, size, f) == size);
        fclose(f);
        free(t);
        free(p);
        free(out);
        return 0;
    }
    unsigned char bad[64] = "3gmI";
    assert(!img3_wrapped_size(bad, 10, 5));                 /* shorter than a header */
    assert(!img3_wrapped_size(bad, 20, 5));                 /* no DATA tag */
    memcpy(bad + 20, "EPYT", 4);
    bad[24] = 200;                                          /* tag runs past the end */
    assert(!img3_wrapped_size(bad, 44, 5));
    bad[0] = 'x';
    assert(!img3_wrapped_size(bad, 44, 5));
    puts("img3: ok");
    return 0;
}
