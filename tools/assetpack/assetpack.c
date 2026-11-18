#include "asset_encode.h"
#include "asset_audio.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <io.h>

static uint8_t *asset_load(const char *path, asset_pack_t *pack)
{
    FILE *file = fopen(path, "rb");
    if(file == NULL) return NULL;
    uint8_t *data = NULL;
    if(fseek(file, 0, SEEK_END) == 0) {
        long size = ftell(file);
        if(size > 0 && (unsigned long)size <= ASSET_MAX_BYTES && fseek(file, 0, SEEK_SET) == 0) {
            data = malloc((size_t)size);
            if(data != NULL && (fread(data, 1, (size_t)size, file) != (size_t)size ||
               asset_pack_open(pack, data, (size_t)size) != ASSET_OK)) { free(data); data = NULL; }
        }
    }
    fclose(file);
    return data;
}

static int asset_number(const char *text, uint32_t *value)
{
    char *end;
    errno = 0;
    unsigned long n = strtoul(text, &end, 10);
    if(text[0] < '0' || text[0] > '9' || *end || errno || n > 1000000UL) return 0;
    *value = (uint32_t)n;
    return 1;
}

static void asset_info(const asset_pack_t *pack)
{
    printf("pack_bytes=%u entries=%u\n", (unsigned)pack->size, (unsigned)pack->count);
    for(uint32_t i = 0; i < pack->count; ++i) {
        asset_entry_t e;
        asset_pack_entry(pack, i, &e);
        uint64_t skip = 0;
        uint32_t maximum = 0;
        for(uint32_t f = 0; f < e.frames; ++f) {
            uint32_t sum = 0;
            for(uint32_t b = 0; b < e.blocks_per_frame; ++b) {
                asset_block_t block;
                asset_entry_block(&e, f, b, &block);
                sum += block.size;
                if(block.codec == ASSET_SKIP) ++skip;
            }
            if(sum > maximum) maximum = sum;
        }
        uint64_t raw = e.type == ASSET_AUDIO ? (uint64_t)asset_audio_position(&e, e.frames) * e.height * 2U : (uint64_t)e.frame_bytes * e.frames;
        printf("%s type=%u %ux%u frames=%u fps=%.3f format=%u version=%u raw_bytes=%llu packed_bytes=%u "
               "packed/raw=%.4f skip_pct=%.2f largest_frame=%u\n", e.name, (unsigned)e.type,
               (unsigned)e.width, (unsigned)e.height, (unsigned)e.frames, (double)e.fps_num / e.fps_den,
               (unsigned)e.format, (unsigned)e.version, (unsigned long long)raw, (unsigned)e.size, (double)e.size / (double)raw,
               100.0 * (double)skip / ((double)e.frames * e.blocks_per_frame), (unsigned)maximum);
    }
}

int main(int argc, char **argv)
{
    if(argc == 3 && strcmp(argv[1], "info") == 0) {
        asset_pack_t pack;
        uint8_t *data = asset_load(argv[2], &pack);
        if(data == NULL) { fprintf(stderr, "Cannot read/validate pack\n"); return 1; }
        asset_info(&pack);
        free(data);
        return 0;
    }
    if(argc < 3 || strcmp(argv[1], "add") != 0) {
        fprintf(stderr, "Usage: assetpack info pack.bin | add pack.bin --id name --type video|anim|image "
                        "--width N --height N --fps N [--input file|-] [--rgba] [--alpha] "
                        "[--dither 0|1] [--accel 1..65537] [--version N] [--append]\n");
        return 2;
    }
    const char *name = NULL, *input = "-", *codec = "pcm";
    uint32_t type = 0, width = 0, height = 0, fps = 30, accel = 1, dither = 0;
    uint32_t version = 1;
    int rgba = 0, alpha = 0, append = 0;
    for(int i = 3; i < argc; ++i) {
        const char *key = argv[i];
        if(strcmp(key, "--rgba") == 0) rgba = 1;
        else if(strcmp(key, "--alpha") == 0) alpha = 1;
        else if(strcmp(key, "--append") == 0) append = 1;
        else {
            if(++i >= argc) return 2;
            const char *value = argv[i];
            if(strcmp(key, "--id") == 0) name = value;
            else if(strcmp(key, "--input") == 0) input = value;
            else if(strcmp(key, "--codec") == 0) codec = value;
            else if(strcmp(key, "--type") == 0) {
                if(strcmp(value, "video") == 0) type = ASSET_VIDEO;
                else if(strcmp(value, "anim") == 0) type = ASSET_ANIM;
                else if(strcmp(value, "image") == 0) type = ASSET_IMAGE;
                else if(strcmp(value, "audio") == 0) type = ASSET_AUDIO;
                else return 2;
            }
            else {
                uint32_t *destination = NULL;
                if(strcmp(key, "--width") == 0) destination = &width;
                else if(strcmp(key, "--height") == 0) destination = &height;
                else if(strcmp(key, "--fps") == 0) destination = &fps;
                else if(strcmp(key, "--dither") == 0) destination = &dither;
                else if(strcmp(key, "--accel") == 0) destination = &accel;
                else if(strcmp(key, "--version") == 0) destination = &version;
                if(destination == NULL || !asset_number(value, destination)) return 2;
            }
        }
    }
    if(dither > 1 || accel == 0 || accel > 65537 || version == 0) return 2;
    asset_encoder_t encoder;
    if(!asset_encode_begin(&encoder, name, type, width, height, fps, rgba, alpha, (int)dither, (int)accel)) {
        fprintf(stderr, "Invalid encoding parameters\n");
        return 2;
    }
    encoder.entry.version = version;
    if (strcmp(codec, "pcm") && strcmp(codec, "adpcm")) { asset_encode_destroy(&encoder); return 2; }
    if (type == ASSET_AUDIO) { encoder.entry.format = !strcmp(codec, "pcm") ? ASSET_PCM16 : ASSET_IMA16; }
    FILE *file = strcmp(input, "-") == 0 ? stdin : fopen(input, "rb");
    if(file == stdin) _setmode(_fileno(stdin), _O_BINARY);
    size_t frame_bytes = type == ASSET_AUDIO ? encoder.entry.frame_bytes : (size_t)width * height * (rgba ? 4U : 3U);
    uint8_t *rgb = malloc(frame_bytes);
    int ok = file != NULL && rgb != NULL;
    while(ok) {
        if (type == ASSET_AUDIO) { frame_bytes = asset_audio_samples(&encoder.entry, encoder.entry.frames) * height * 2U; }
        size_t bytes = fread(rgb, 1, frame_bytes, file);
        if(bytes == 0) { if(ferror(file)) ok = 0; break; }
        if(bytes != frame_bytes || !(type == ASSET_AUDIO ? asset_encode_audio(&encoder, (const int16_t *)rgb,
            (uint32_t)frame_bytes / height / 2U) : asset_encode_frame(&encoder, rgb))) ok = 0;
    }
    if(file != NULL && file != stdin) fclose(file);
    free(rgb);
    asset_pack_t previous;
    uint8_t *old = append ? asset_load(argv[2], &previous) : NULL;
    if(append && old == NULL) ok = 0;
    asset_blob_t result = {0};
    if(ok) ok = asset_encode_finish(&encoder, append ? &previous : NULL, &result);
    free(old);
    asset_encode_destroy(&encoder);
    asset_pack_t validated;
    if(ok) ok = asset_pack_open(&validated, result.data, result.size) == ASSET_OK;
    if(ok) {
        file = fopen(argv[2], "wb");
        ok = file != NULL;
        if(file != NULL) {
            ok = fwrite(result.data, 1, result.size, file) == result.size;
            if(fclose(file) != 0) ok = 0;
        }
    }
    free(result.data);
    if(!ok) fprintf(stderr, "Encoding failed (bad input, duplicate id, limit, or IO error)\n");
    return ok ? 0 : 1;
}
