#ifndef TEST_XMEM_H
#define TEST_XMEM_H
#include <stdint.h>
#include <stddef.h>
typedef void *XMEM_Handle;
typedef struct { uint32_t regionBase, regionStartAddr, regionSize; } XMEM_Params;
#define XMEM_STATUS_SUCCESS 0
void XMEMWFF3_init(void);
XMEM_Handle XMEMWFF3_open(XMEM_Params *params);
int XMEMWFF3_close(XMEM_Handle handle);
int XMEMWFF3_read(XMEM_Handle handle, size_t offset, void *data, size_t size, unsigned flags);
int XMEMWFF3_write(XMEM_Handle handle, size_t offset, void *data, size_t size, unsigned flags);
int XMEMWFF3_erase(XMEM_Handle handle, size_t offset, size_t size);
#endif
