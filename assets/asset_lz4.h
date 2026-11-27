#ifndef ASSET_LZ4_H
#define ASSET_LZ4_H

/* The bundled C ABI keeps LVGL headers out of the pack API. */
int LZ4_decompress_safe(const char *source, char *dest, int size, int capacity);
int asset_lz4_decode(const char *source, char *dest, int size, int capacity);

#if CC35_LZ4_FAST == 2
#define ASSET_LZ4_DECODE asset_lz4_decode
#else
#define ASSET_LZ4_DECODE LZ4_decompress_safe
#endif
#endif
