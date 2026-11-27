#include "asset_lz4.h"
#if CC35_LZ4_FAST == 2 || defined(ASSET_LZ4_TEST)
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static size_t asset_lz4_length(const uint8_t **in, const uint8_t *limit)
{
    size_t length = 15;
    while (*in < limit) {
        unsigned extra = *(*in)++;
        length += extra;
        if (extra != 255) { return length; }
    }
    return SIZE_MAX;
}

static void asset_lz4_copy8(uint8_t *dest, const uint8_t *source)
{
    uint32_t lo, hi;
    memcpy(&lo, source, 4);
    memcpy(&hi, source + 4, 4);
    memcpy(dest, &lo, 4);
    memcpy(dest + 4, &hi, 4);
}

static void asset_lz4_match(uint8_t *out, size_t offset, size_t length)
{
    if (offset == 1) {
        memset(out, out[-1], length);
        return;
    }
    if (offset == 2 || offset == 4) {
        uint32_t word;
        if (offset == 2) {
            uint8_t repeat[4] = {out[-2], out[-1], out[-2], out[-1]};
            memcpy(&word, repeat, 4);
        } else { memcpy(&word, out - 4, 4); }
        while (length >= 4) {
            memcpy(out, &word, 4);
            out += 4;
            length -= 4;
        }
    } else if (offset >= 8) {
        while (length >= 8) {
            asset_lz4_copy8(out, out - offset);
            out += 8;
            length -= 8;
        }
    }
    while (length--) {
        *out = *(out - offset);
        ++out;
    }
}

int asset_lz4_decode(const char *source, char *dest, int size, int capacity)
{
    /* Packs decode into distinct buffers with an exact output size. Let LVGL
     * handle other calls and edge encodings, including its legacy offset zero. */
    uintptr_t src = (uintptr_t)source, dst = (uintptr_t)dest;
    if (source && dest && size >= 16 && size <= 65536 && capacity >= 12 && capacity <= 65536 &&
        (src < dst ? dst - src >= (unsigned)size : src - dst >= (unsigned)capacity)) {
        const uint8_t *in = (const uint8_t *)source, *end = in + size;
        uint8_t *out = (uint8_t *)dest, *limit = out + capacity;
        while (in < end) {
            unsigned token = *in++;
            size_t literals = token >> 4, length = token & 15u;
            if (literals == 15) { literals = asset_lz4_length(&in, end - 15); }
            size_t available = (size_t)(end - in), space = (size_t)(limit - out);
            if (literals > available || literals > space) { break; }
            if (literals == available && literals == space) {
                memcpy(out, in, literals);
                return capacity;
            }
            /* Match start must leave room for the final literal-only sequence. */
            if (available - literals < 8 || space - literals < 12) { break; }
            while (literals >= 16) {
                asset_lz4_copy8(out, in);
                asset_lz4_copy8(out + 8, in + 8);
                out += 16;
                in += 16;
                literals -= 16;
            }
            if (literals >= 8) {
                asset_lz4_copy8(out, in);
                out += 8;
                in += 8;
                literals -= 8;
            }
            while (literals--) { *out++ = *in++; }
            size_t offset = in[0] | (size_t)in[1] << 8;
            in += 2;
            if (!offset || offset > (size_t)(out - (uint8_t *)dest)) { break; }
            if (length == 15) { length = asset_lz4_length(&in, end - 5); }
            if (length == SIZE_MAX || length + 4 > (size_t)(limit - out) - 5) { break; }
            length += 4;
            asset_lz4_match(out, offset, length);
            out += length;
        }
    }
    return LZ4_decompress_safe(source, dest, size, capacity);
}
#endif
