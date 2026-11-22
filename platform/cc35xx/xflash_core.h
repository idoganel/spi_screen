#ifndef XFLASH_CORE_H
#define XFLASH_CORE_H
#include <stddef.h>
#include <stdint.h>

#define XFLASH_ADDRESS_LIMIT UINT32_C(0x1000000)
#define XFLASH_JOB_MAX 16383u
#define XFLASH_PAGE_BYTES 256u
#define XFLASH_SFDP_MAX 256u
typedef struct {
    uint32_t jedec, bytes;
    uint64_t physical_bytes;
    const char *name;
    uint8_t present, limited, sfdp, erase4, erase32, erase64;
} xflash_identity_t;
typedef struct { uint32_t bytes; uint8_t opcode; } xflash_erase_t;
typedef struct {
    void *context;
    void (*select)(void *context, int active);
    int (*exchange)(void *context, const void *tx, void *rx, size_t bytes);
} xflash_io_t;

/* Header includes parameter headers. BFPT is fetched separately at its pointer. */
int xflash_bfpt_location(const uint8_t *header, size_t size, uint32_t *address, size_t *bytes);
void xflash_identify(xflash_identity_t *id, const uint8_t jedec[3], const uint8_t *bfpt, size_t bytes);
int xflash_range(const xflash_identity_t *id, uint32_t address, size_t bytes);
int xflash_erase_next(const xflash_identity_t *id, uint32_t address, uint32_t left, xflash_erase_t *erase);
size_t xflash_page_size(uint32_t address, size_t left);
size_t xflash_encode(uint8_t out[5], uint8_t opcode, uint32_t address, int addressed, int dummy);
/* One select window, bounded jobs, and unconditional deselect on errors. */
int xflash_command(const xflash_io_t *io, uint8_t opcode, uint32_t address, int addressed,
    int dummy, const void *tx, void *rx, size_t bytes);
void xflash_pattern(void *dst, uint32_t address, size_t bytes, uint32_t seed);
int xflash_verify(const void *src, uint32_t address, size_t bytes, uint32_t seed, uint32_t *mismatch);
#endif
