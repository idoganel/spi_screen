#ifndef ASSET_AUDIO_H
#define ASSET_AUDIO_H
#include "asset_pack.h"

#define ASSET_AUDIO_SUFFIX "_audio"
enum { ASSET_PCM16 = 4, ASSET_IMA16 = 5, ASSET_ADPCM = 3 };
typedef struct {
    const asset_entry_t *entry;
    asset_block_t block;
    uint32_t frame, sample, count;
    int predictor[2], index[2];
} asset_audio_t;

uint32_t asset_audio_position(const asset_entry_t *entry, uint32_t frame);
uint32_t asset_audio_samples(const asset_entry_t *entry, uint32_t frame);
uint32_t asset_audio_stored(uint32_t samples, uint32_t channels, uint32_t format);
asset_error_t asset_audio_find(const asset_pack_t *pack, const asset_entry_t *video, asset_entry_t *audio);
/* Field limits only (rate, channels, format, <=150 frames / 5 s); the windowed X2
 * validator uses this and checks the block data itself through its reader. */
asset_error_t asset_audio_check_fields(const asset_entry_t *entry);
asset_error_t asset_audio_validate(const asset_entry_t *entry);
asset_error_t asset_audio_begin(asset_audio_t *audio, const asset_entry_t *entry, uint32_t frame);
/* Always emits stereo PCM16, duplicating mono; returns sample frames, zero at EOF. */
uint32_t asset_audio_read(asset_audio_t *audio, int16_t *stereo, uint32_t frames);
/* Host converter: independent IMA blocks, first sample in the channel header. */
size_t asset_audio_encode(uint8_t *out, const int16_t *pcm, uint32_t samples, uint32_t channels);
#endif
