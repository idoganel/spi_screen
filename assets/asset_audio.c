#include "asset_audio.h"
#include <string.h>
#include <stdlib.h>

static const int asset_audio_steps[89] = {
    7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,
    88,97,107,118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,544,
    598,658,724,796,876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,
    2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,
    11487,12635,13899,15289,16818,18500,20350,22385,24623,27086,29794,32767};
static const int asset_audio_indices[8] = {-1,-1,-1,-1,2,4,6,8};

static int asset_audio_s16(const uint8_t *p)
{
    unsigned n = (unsigned)p[0] | (unsigned)p[1] << 8;
    return n < 32768U ? (int)n : (int)n - 65536;
}

static int asset_audio_nibble(int *predictor, int *index, unsigned code)
{
    int step = asset_audio_steps[*index];
    int delta = step / 8 + ((code & 1U) ? step / 4 : 0) +
        ((code & 2U) ? step / 2 : 0) + ((code & 4U) ? step : 0);
    *predictor += (code & 8U) ? -delta : delta;
    if (*predictor < -32768) { *predictor = -32768; }
    if (*predictor > 32767) { *predictor = 32767; }
    *index += asset_audio_indices[code & 7U];
    if (*index < 0) { *index = 0; }
    if (*index > 88) { *index = 88; }
    return *predictor;
}

uint32_t asset_audio_position(const asset_entry_t *e, uint32_t frame)
{
    return (uint32_t)((uint64_t)frame * e->width * e->fps_den / e->fps_num);
}

uint32_t asset_audio_samples(const asset_entry_t *e, uint32_t frame)
{
    return asset_audio_position(e, frame + 1U) - asset_audio_position(e, frame);
}

uint32_t asset_audio_stored(uint32_t samples, uint32_t channels, uint32_t format)
{
    return format == ASSET_PCM16 ? samples * channels * 2U :
        channels * 4U + ((samples - 1U) * channels + 1U) / 2U;
}

asset_error_t asset_audio_find(const asset_pack_t *pack, const asset_entry_t *video, asset_entry_t *audio)
{
    char name[32];
    size_t n = strlen(video->name);
    if (video->type != ASSET_VIDEO || n + sizeof(ASSET_AUDIO_SUFFIX) > sizeof(name)) { return ASSET_ERR_ENTRY; }
    memcpy(name, video->name, n);
    memcpy(name + n, ASSET_AUDIO_SUFFIX, sizeof(ASSET_AUDIO_SUFFIX));
    asset_error_t error = asset_pack_find(pack, name, audio);
    return error || audio->type != ASSET_AUDIO ? ASSET_ERR_ENTRY : ASSET_OK;
}

asset_error_t asset_audio_check_fields(const asset_entry_t *e)
{
    if ((e->width != 22050 && e->width != 44100) || (e->height != 1 && e->height != 2) ||
        (e->format != ASSET_PCM16 && e->format != ASSET_IMA16) ||
        e->frames > 150 || (uint64_t)e->frames * e->fps_den > 5ULL * e->fps_num ||
        e->fps_num > 30ULL * e->fps_den || e->fps_num < e->fps_den) { return ASSET_ERR_ENTRY; }
    return ASSET_OK;
}

asset_error_t asset_audio_validate(const asset_entry_t *e)
{
    if (asset_audio_check_fields(e)) { return ASSET_ERR_ENTRY; }
    uint32_t cursor = e->frames * ASSET_BLOCK_SIZE;
    if (cursor > e->size) { return ASSET_ERR_BOUNDS; }
    for (uint32_t f = 0; f < e->frames; ++f) {
        asset_block_t b;
        const uint8_t *d = e->data + f * ASSET_BLOCK_SIZE;
        uint32_t count = asset_audio_samples(e, f);
        uint32_t bytes = asset_audio_stored(count, e->height, e->format);
        uint32_t codec = e->format == ASSET_PCM16 ? ASSET_RAW : ASSET_ADPCM;
        if (asset_read_u32(d + 8) != cursor || bytes > e->size - cursor) { return ASSET_ERR_BOUNDS; }
        asset_entry_block(e, f, 0, &b);
        if (b.size != bytes || b.codec != codec) { return ASSET_ERR_BLOCK; }
        if (codec == ASSET_ADPCM) {
            for (uint32_t c = 0; c < e->height; ++c) {
                if (b.data[c * 4U + 2U] > 88 || b.data[c * 4U + 3U]) { return ASSET_ERR_BLOCK; }
            }
            if (((count - 1U) * e->height & 1U) && (b.data[bytes - 1U] & 0xf0U)) { return ASSET_ERR_BLOCK; }
        }
        cursor += bytes;
    }
    return cursor == e->size ? ASSET_OK : ASSET_ERR_BOUNDS;
}

static void asset_audio_block(asset_audio_t *a)
{
    asset_entry_block(a->entry, a->frame, 0, &a->block);
    a->sample = 0;
    a->count = asset_audio_samples(a->entry, a->frame);
    if (a->entry->format == ASSET_IMA16) {
        for (uint32_t c = 0; c < a->entry->height; ++c) {
            a->predictor[c] = asset_audio_s16(a->block.data + c * 4U);
            a->index[c] = a->block.data[c * 4U + 2U];
        }
    }
}

asset_error_t asset_audio_begin(asset_audio_t *a, const asset_entry_t *e, uint32_t frame)
{
    if (!a || !e || e->type != ASSET_AUDIO || frame >= e->frames) { return ASSET_ERR_ARGUMENT; }
    memset(a, 0, sizeof(*a));
    a->entry = e; a->frame = frame;
    asset_audio_block(a);
    return ASSET_OK;
}

uint32_t asset_audio_read(asset_audio_t *a, int16_t *out, uint32_t frames)
{
    uint32_t done = 0, channels = a->entry->height;
    while (done < frames && a->frame < a->entry->frames) {
#if defined(_WIN32) || (defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__)
        /* Validated PCM blocks already match the interleaved ring. Leave a
         * short final fill to the scalar path and its caller's EOF handling. */
        uint32_t left = a->count - a->sample;
        if (channels == 2 && a->entry->format == ASSET_PCM16 &&
            ((uintptr_t)a->block.data & 1U) == 0 &&
            (a->frame + 1U < a->entry->frames || left >= frames - done)) {
            uint32_t n = left < frames - done ? left : frames - done;
            memcpy(out, a->block.data + 4U * a->sample, 4U * n);
            out += 2U * n;
            done += n;
            a->sample += n;
            if (a->sample == a->count && ++a->frame < a->entry->frames) { asset_audio_block(a); }
            continue;
        }
#endif
        int value[2] = {0, 0};
        for (uint32_t c = 0; c < channels; ++c) {
            if (a->entry->format == ASSET_PCM16) {
                value[c] = asset_audio_s16(a->block.data + (a->sample * channels + c) * 2U);
            } else if (a->sample == 0) { value[c] = a->predictor[c]; }
            else {
                uint32_t nibble = (a->sample - 1U) * channels + c;
                unsigned code = (a->block.data[channels * 4U + nibble / 2U] >> ((nibble & 1U) * 4U)) & 15U;
                value[c] = asset_audio_nibble(&a->predictor[c], &a->index[c], code);
            }
        }
        *out++ = (int16_t)value[0]; *out++ = (int16_t)value[channels - 1U];
        ++done;
        if (++a->sample == a->count && ++a->frame < a->entry->frames) { asset_audio_block(a); }
    }
    return done;
}

size_t asset_audio_encode(uint8_t *out, const int16_t *pcm, uint32_t samples, uint32_t channels)
{
    int predictor[2], index[2];
    size_t bytes = asset_audio_stored(samples, channels, ASSET_IMA16);
    memset(out, 0, bytes);
    for (uint32_t c = 0; c < channels; ++c) {
        predictor[c] = pcm[c]; index[c] = 0;
        int delta = samples > 1 ? abs((int)pcm[channels + c] - pcm[c]) : 0;
        while (index[c] < 88 && asset_audio_steps[index[c]] < delta) { ++index[c]; }
        out[c * 4U] = (uint8_t)predictor[c]; out[c * 4U + 1U] = (uint8_t)((unsigned)predictor[c] >> 8);
        out[c * 4U + 2U] = (uint8_t)index[c];
    }
    for (uint32_t s = 1; s < samples; ++s) {
        for (uint32_t c = 0; c < channels; ++c) {
            int delta = pcm[s * channels + c] - predictor[c];
            unsigned code = delta < 0 ? 8U : 0U;
            if (delta < 0) { delta = -delta; }
            int step = asset_audio_steps[index[c]];
            if (delta >= step) { code |= 4U; delta -= step; }
            if (delta >= step / 2) { code |= 2U; delta -= step / 2; }
            if (delta >= step / 4) { code |= 1U; }
            asset_audio_nibble(&predictor[c], &index[c], code);
            uint32_t n = (s - 1U) * channels + c;
            out[channels * 4U + n / 2U] |= (uint8_t)(code << ((n & 1U) * 4U));
        }
    }
    return bytes;
}
