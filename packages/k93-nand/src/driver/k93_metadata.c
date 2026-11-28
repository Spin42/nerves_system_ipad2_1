// SPDX-License-Identifier: GPL-2.0-only
#include "k93_metadata.h"

/* Evaluate n steps of x <- a*x+c modulo 2^32 by affine composition.
 * Unsigned arithmetic deliberately wraps. No shared mutable table is needed.
 */
static uint32_t table_word(uint32_t index)
{
    uint32_t n = 763u * (index + 1u);
    uint32_t a = 1664525u, c = 1013904223u;
    uint32_t state = 0x50f4546au;
    while (n != 0u) {
        if ((n & 1u) != 0u)
            state = a * state + c;
        c = (a + 1u) * c;
        a = a * a;
        n >>= 1;
    }
    return state;
}

int k93_ppn_xor_metadata(uint32_t row, uint8_t *metadata, size_t length)
{
    uint32_t word, byte;
    if (metadata == NULL || length != 16u)
        return 0;
    for (word = 0; word < 3u; ++word) {
        uint32_t mask = table_word((row + word) & 255u);
        /* Byte access permits unaligned buffers and fixes little-endian order. */
        for (byte = 0; byte < 4u; ++byte)
            metadata[word * 4u + byte] ^= (uint8_t)(mask >> (byte * 8u));
    }
    return 1;
}
