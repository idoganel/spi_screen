#include "xflash_core.h"
#include <string.h>

static uint32_t xflash_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

int xflash_bfpt_location(const uint8_t *h, size_t size, uint32_t *address, size_t *bytes)
{
    if (size < 16 || memcmp(h, "SFDP", 4) || h[5] != 1 ||
        (size_t)h[6] + 1 > (size - 8) / 8) { return -1; }
    unsigned best = 0;
    int found = 0;
    for (unsigned i = 0; i <= h[6]; ++i) {
        const uint8_t *p = h + 8 + i * 8;
        if (p[0] != 0 || p[7] != 0xff || p[2] != 1 || p[3] < 9 ||
            p[3] > XFLASH_SFDP_MAX / 4 || (found && p[1] < best)) { continue; }
        uint32_t a = (uint32_t)p[4] | (uint32_t)p[5] << 8 | (uint32_t)p[6] << 16;
        size_t n = (size_t)p[3] * 4;
        if (a > XFLASH_ADDRESS_LIMIT - n) { continue; }
        *address = a; *bytes = n; best = p[1]; found = 1;
    }
    return found ? 0 : -1;
}

static const char *xflash_part(uint32_t jedec)
{
    /* Names only: geometry and opcodes never depend on this table. */
    static const struct { uint16_t prefix; const char *names[5]; } parts[] = {
        {0xef40, {"W25Q16JV", "W25Q32JV", "W25Q64JV", "W25Q128JV", "W25Q256JV"}},
        {0xef70, {"W25Q16JV", "W25Q32JV", "W25Q64JV", "W25Q128JV", "W25Q256JV"}},
        {0xef60, {"W25Q16JW", "W25Q32JW", "W25Q64JW", "W25Q128JW", "W25Q256JW"}},
        {0xef80, {"W25Q16JW", "W25Q32JW", "W25Q64JW", "W25Q128JW", "W25Q256JW"}},
        {0x9d60, {"IS25LP016", "IS25LP032", "IS25LP064", "IS25LP128", "IS25LP256"}},
        {0x9d70, {"IS25WP016", "IS25WP032", "IS25WP064", "IS25WP128", "IS25WP256"}}
    };
    unsigned capacity = jedec & 255u;
    for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); ++i) {
        if ((jedec >> 8) == parts[i].prefix && capacity >= 21 && capacity <= 25) {
            return parts[i].names[capacity - 21];
        }
    }
    return "unknown";
}

void xflash_identify(xflash_identity_t *id, const uint8_t jedec[3], const uint8_t *b, size_t n)
{
    int four_byte_only = 0;
    memset(id, 0, sizeof(*id));
    id->jedec = (uint32_t)jedec[0] << 16 | (uint32_t)jedec[1] << 8 | jedec[2];
    id->name = xflash_part(id->jedec);
    if (!id->jedec || id->jedec == 0xffffff) { return; }
    id->present = 1;
    if (jedec[2] >= 12 && jedec[2] < 63) { id->physical_bytes = UINT64_C(1) << jedec[2]; }
    /* The fallback is the baseline single-I/O command set requested by X1. */
    id->erase4 = 0x20; id->erase32 = 0x52; id->erase64 = 0xd8;
    if (b && n >= 36) {
        uint32_t density = xflash_u32(b + 4);
        uint64_t bits = 0;
        if (!(density & 0x80000000u)) { bits = (uint64_t)density + 1; }
        else if ((density & 0x7fffffffu) >= 3 && (density & 0x7fffffffu) < 63) {
            bits = UINT64_C(1) << (density & 0x7fffffffu);
        }
        /* X1 cannot operate parts that require four address bytes even below 16 MiB. */
        unsigned addressing = (xflash_u32(b) >> 17) & 3u;
        int density_valid = bits >= 32768 && !(bits & 7u);
        if (density_valid && addressing <= 1) {
            id->physical_bytes = bits / 8; id->sfdp = 1;
            id->erase4 = id->erase32 = id->erase64 = 0;
            uint32_t first = xflash_u32(b);
            if ((first & 3u) == 1 && (uint8_t)(first >> 8) == 0x20) { id->erase4 = 0x20; }
            for (unsigned i = 0; i < 4; ++i) {
                unsigned exponent = b[28 + 2 * i];
                uint8_t opcode = b[29 + 2 * i];
                if (!opcode || opcode == 0xff) { continue; }
                if (exponent == 12 && opcode == 0x20) { id->erase4 = opcode; }
                if (exponent == 15 && opcode == 0x52) { id->erase32 = opcode; }
                if (exponent == 16 && opcode == 0xd8) { id->erase64 = opcode; }
            }
            if (id->erase4 == 0xff) { id->erase4 = 0; }
        } else if (density_valid && addressing == 2) {
            /* Reject rather than silently issue three-byte commands to a four-byte-only part. */
            id->physical_bytes = bits / 8; id->sfdp = 1; four_byte_only = 1;
            id->erase4 = id->erase32 = id->erase64 = 0;
        }
    }
    id->limited = id->physical_bytes > XFLASH_ADDRESS_LIMIT;
    id->bytes = four_byte_only ? 0 : id->limited ? XFLASH_ADDRESS_LIMIT : (uint32_t)id->physical_bytes;
}

int xflash_range(const xflash_identity_t *id, uint32_t address, size_t bytes)
{
    return id->present && address <= id->bytes && bytes <= id->bytes - address;
}

int xflash_erase_next(const xflash_identity_t *id, uint32_t a, uint32_t left, xflash_erase_t *e)
{
    if (!left || (a & 4095u) || (left & 4095u) || !xflash_range(id, a, left)) { return -1; }
    const xflash_erase_t choices[] = {{65536, id->erase64}, {32768, id->erase32}, {4096, id->erase4}};
    for (unsigned i = 0; i < 3; ++i) {
        if (choices[i].opcode && !(a % choices[i].bytes) && left >= choices[i].bytes) {
            *e = choices[i]; return 0;
        }
    }
    return -1;
}

size_t xflash_page_size(uint32_t address, size_t left)
{
    size_t room = XFLASH_PAGE_BYTES - (address & (XFLASH_PAGE_BYTES - 1));
    return left < room ? left : room;
}

size_t xflash_encode(uint8_t out[5], uint8_t opcode, uint32_t a, int addressed, int dummy)
{
    size_t n = 1;
    out[0] = opcode;
    if (addressed) { out[n++] = (uint8_t)(a >> 16); out[n++] = (uint8_t)(a >> 8); out[n++] = (uint8_t)a; }
    if (dummy) { out[n++] = 0; }
    return n;
}

int xflash_command(const xflash_io_t *io, uint8_t opcode, uint32_t address, int addressed,
    int dummy, const void *tx, void *rx, size_t bytes)
{
    uint8_t header[5];
    size_t count = xflash_encode(header, opcode, address, addressed, dummy);
    io->select(io->context, 1);
    int result = io->exchange(io->context, header, NULL, count);
    while (!result && bytes) {
        count = bytes > XFLASH_JOB_MAX ? XFLASH_JOB_MAX : bytes;
        result = io->exchange(io->context, tx, rx, count);
        if (tx) { tx = (const uint8_t *)tx + count; }
        if (rx) { rx = (uint8_t *)rx + count; }
        bytes -= count;
    }
    io->select(io->context, 0);
    return result;
}

static uint8_t xflash_pattern_byte(uint32_t a, uint32_t seed)
{
    uint32_t x = a ^ seed ^ UINT32_C(0x9e3779b9);
    x ^= x >> 16; x *= UINT32_C(0x7feb352d); x ^= x >> 15;
    return (uint8_t)(x ^ (x >> 8));
}
void xflash_pattern(void *dst, uint32_t a, size_t n, uint32_t seed)
{
    uint8_t *p = dst;
    for (size_t i = 0; i < n; ++i) { p[i] = xflash_pattern_byte(a + (uint32_t)i, seed); }
}
int xflash_verify(const void *src, uint32_t a, size_t n, uint32_t seed, uint32_t *mismatch)
{
    const uint8_t *p = src;
    for (size_t i = 0; i < n; ++i) {
        if (p[i] != xflash_pattern_byte(a + (uint32_t)i, seed)) { *mismatch = a + (uint32_t)i; return -1; }
    }
    return 0;
}
