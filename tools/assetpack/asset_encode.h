#ifndef ASSET_ENCODE_H
#define ASSET_ENCODE_H
#include "asset_pack.h"
typedef struct {
    uint8_t *data;
    size_t size, capacity;
} asset_blob_t;
typedef struct {
    asset_entry_t entry;
    asset_blob_t payload, table;
    uint8_t *previous, *converted, *scratch;
    int rgba, alpha, dither, acceleration;
} asset_encoder_t;
int asset_encode_begin(asset_encoder_t *encoder, const char *name, uint32_t type,
                       uint32_t width, uint32_t height, uint32_t fps, int rgba,
                       int alpha, int dither, int acceleration);
int asset_encode_frame(asset_encoder_t *encoder, const uint8_t *rgb);
int asset_encode_audio(asset_encoder_t *encoder, const int16_t *pcm, uint32_t samples);
/* Optional existing validated pack; output is a newly allocated complete pack. */
int asset_encode_finish(asset_encoder_t *encoder, const asset_pack_t *existing, asset_blob_t *output);
void asset_encode_destroy(asset_encoder_t *encoder);
void asset_convert_pixels(uint8_t *dest, const uint8_t *rgb, uint32_t width, uint32_t height,
                          int rgba, int alpha, int wire, int dither);
#endif
