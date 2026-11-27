#include "asset_lz4.h"
#if CC35_LZ4_FAST == 2 || defined(ASSET_LZ4_TEST)
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* The bundled decoder's x86 shortcut accepts a few extra tail encodings.
 * Match the reference for this build, including its error cursor. */
#if !defined(ASSET_LZ4_SAFE_LOOP) && (defined(__i386__) || defined(_M_IX86) || \
    defined(__x86_64__) || defined(_M_X64) || \
    (defined(__aarch64__) && (defined(__APPLE__) || !defined(__clang__))))
#define ASSET_LZ4_FAST_LOOP 1
#else
#define ASSET_LZ4_FAST_LOOP 0
#endif

static size_t asset_lz4_length(const uint8_t **in, const uint8_t *limit)
{
    size_t length = 15;
    for (;;) {
        unsigned extra = *(*in)++;
        length += extra;
        if (*in > limit || (sizeof(length) == 4 && length - 15 > INT32_MAX)) { return SIZE_MAX; }
        if (extra != 255) { return length; }
    }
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
    if (offset <= 1) {
        /* The bundled decoder accepts offset zero and expands it to zeros. */
        memset(out, offset ? out[-1] : 0, length);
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

static void asset_lz4_literals(uint8_t *out, const uint8_t *in, size_t length)
{
    uintptr_t src = (uintptr_t)in, dst = (uintptr_t)out;
    if ((src < dst ? dst - src : src - dst) < length) {
        memmove(out, in, length);
        return;
    }
    while (length >= 16) {
        asset_lz4_copy8(out, in);
        asset_lz4_copy8(out + 8, in + 8);
        out += 16;
        in += 16;
        length -= 16;
    }
    if (length >= 8) {
        asset_lz4_copy8(out, in);
        out += 8;
        in += 8;
        length -= 8;
    }
    while (length--) { *out++ = *in++; }
}

int asset_lz4_decode(const char *source, char *dest, int size, int capacity)
{
    if (!source || size <= 0 || capacity < 0) { return -1; }
    if (!capacity) { return size == 1 && *source == 0 ? 0 : -1; }
    if (!dest) { return -1; }
    const uint8_t *start = (const uint8_t *)source, *in = start, *end = start + size;
    uint8_t *base = (uint8_t *)dest, *out = base, *limit = base + capacity;
#if ASSET_LZ4_FAST_LOOP
    int fast_loop = capacity >= 64;
#endif
    while (in < end) {
        unsigned token = *in++;
        size_t literals = token >> 4, length = token & 15u;
        int short_literals = literals != 15;
        if (!short_literals) {
            if (end - in <= 15) { break; }
            literals = asset_lz4_length(&in, end - 15);
        }
        size_t available = (size_t)(end - in), space = (size_t)(limit - out);
        if (literals == SIZE_MAX) { break; }
        int shortcut;
#if ASSET_LZ4_FAST_LOOP
        if (fast_loop) {
            shortcut = short_literals ? available >= 17 :
                literals + 32 <= available && literals + 32 <= space;
            fast_loop = shortcut;
        } else
#endif
        {
            shortcut = short_literals && available >= 17 && space >= 32;
        }
        /* Outside the reference's shortcut, only a final literal run may
         * consume the space reserved for the next match and block tail. */
        if (!shortcut && (literals + 8 > available || literals + 12 > space)) {
            if (literals != available || literals > space) { break; }
            memmove(out, in, literals);
            return (int)(out - base + literals);
        }
        asset_lz4_literals(out, in, literals);
        out += literals;
        in += literals;
        size_t offset = in[0] | (size_t)in[1] << 8;
        in += 2;
        int short_match = length != 15;
        if (!short_match) {
            if (end - in < 4) { ++in; break; }
            length = asset_lz4_length(&in, end - 4);
            if (length == SIZE_MAX) { break; }
        }
        if (offset > (size_t)(out - base)) { break; }
        length += 4;
        space -= literals;
#if ASSET_LZ4_FAST_LOOP
        if (fast_loop && (space < 64 || length >= space - 64)) { fast_loop = 0; }
#endif
        if (length + 5 > space && !(shortcut && short_match && offset >= 8)) { break; }
        asset_lz4_match(out, offset, length);
        out += length;
    }
    return -(int)(in - start) - 1;
}
#endif
