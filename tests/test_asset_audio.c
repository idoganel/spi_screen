#include "asset_encode.h"
#include "asset_audio.h"
#include "asset_av.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
static void asset_test_sign(uint8_t *p)
{
    uint32_t count = asset_read_u32(p + 16);
    for (uint32_t i = 0; i < count; ++i) {
        uint8_t *m = p + 32U + i * 80U;
        asset_write_u32(m + 72, asset_crc32(p + asset_read_u32(m + 64), asset_read_u32(m + 68)));
    }
    asset_write_u32(p + 28, asset_pack_crc32(p, asset_read_u32(p + 12)));
}
static void asset_test_spans(asset_entry_t entry, uint32_t total)
{
    /* Identical bytes one byte off alignment force the old scalar decoder. */
    uint8_t *aligned = malloc(entry.size), *odd = malloc(entry.size + 1U);
    CHECK(aligned && odd);
    memcpy(aligned, entry.data, entry.size);
    memcpy(odd + 1, entry.data, entry.size);
    entry.data = aligned;
    asset_entry_t reference = entry;
    reference.data = odd + 1;
    asset_audio_t span, scalar;
    CHECK(!asset_audio_begin(&span, &entry, 0) && !asset_audio_begin(&scalar, &reference, 0));
    for (uint32_t pos = 0; pos < total * 3U; pos += 256U) {
        int16_t a[512], b[512];
        uint32_t done = 0;
        while (done < 256U) {
            uint32_t n = asset_audio_read(&span, a + 2U * done, 256U - done);
            CHECK(n == asset_audio_read(&scalar, b + 2U * done, 256U - done));
            CHECK(span.frame == scalar.frame && span.sample == scalar.sample);
            if (!n) {
                CHECK(done > 0 && (pos + done) % total == 0);
                CHECK(!asset_audio_begin(&span, &entry, 0) && !asset_audio_begin(&scalar, &reference, 0));
            }
            done += n;
        }
        CHECK(!memcmp(a, b, sizeof(a)));
    }
    free(odd);
    free(aligned);
}

static void asset_test_audio(uint32_t rate, uint32_t channels, uint32_t format)
{
    asset_encoder_t encoder;
    asset_blob_t video = {0}, result = {0};
    uint8_t *rgb = calloc(240U * 240U, 3);
    CHECK(rgb);
    CHECK(asset_encode_begin(&encoder, "clip", ASSET_VIDEO, 240, 240, 30, 0, 0, 0, 1));
    for (unsigned i = 0; i < 3; ++i) { CHECK(asset_encode_frame(&encoder, rgb)); }
    CHECK(asset_encode_finish(&encoder, NULL, &video));
    asset_encode_destroy(&encoder); free(rgb);
    asset_pack_t pack;
    CHECK(asset_pack_open(&pack, video.data, video.size) == ASSET_OK);
    CHECK(asset_read_u32(video.data + 8) == 1); /* Backward compatibility. */
    CHECK(asset_encode_begin(&encoder, "clip_audio", ASSET_AUDIO, rate, channels, 30, 0, 0, 0, 1));
    encoder.entry.format = format;
    uint32_t count = rate / 30U, total = count * 3U;
    int16_t *pcm = malloc(total * channels * sizeof(*pcm));
    int16_t *decoded = calloc(total * 2U, sizeof(*decoded));
    CHECK(pcm && decoded);
    for (uint32_t s = 0; s < total; ++s) {
        for (uint32_t c = 0; c < channels; ++c) {
            pcm[s * channels + c] = (int16_t)(12000 * sin(6.283185307179586 * (c ? 600 : 1000) * s / rate));
        }
    }
    for (uint32_t f = 0; f < 3; ++f) {
        CHECK(asset_audio_position(&encoder.entry, f) == f * count);
        CHECK(asset_audio_samples(&encoder.entry, f) == count);
        CHECK(asset_encode_audio(&encoder, pcm + f * count * channels, count));
    }
    CHECK(asset_encode_finish(&encoder, &pack, &result));
    asset_encode_destroy(&encoder);
    CHECK(asset_read_u32(result.data + 8) == 2);
    CHECK(asset_pack_open(&pack, result.data, result.size) == ASSET_OK);
    asset_entry_t v, a;
    CHECK(!asset_pack_find(&pack, "clip", &v));
    CHECK(!asset_audio_find(&pack, &v, &a));
    if (channels == 2 && format == ASSET_PCM16) { asset_test_spans(a, total); }
    for (uint32_t band = 0; band < 8; ++band) {
        asset_block_t block;
        CHECK(!asset_av_band(&v, 2, band, &block) && block.codec != ASSET_SKIP);
    }
    asset_audio_t stream;
    CHECK(!asset_audio_begin(&stream, &a, 0));
    uint32_t done = 0;
    while (done < total) {
        uint32_t n = asset_audio_read(&stream, decoded + done * 2U, 127);
        CHECK(n); done += n;
    }
    CHECK(done == total && !asset_audio_read(&stream, decoded, 1));
    double square = 0;
    int maximum = 0;
    for (uint32_t s = 0; s < total; ++s) {
        for (uint32_t c = 0; c < 2; ++c) {
            int error = abs((int)decoded[s * 2U + c] - pcm[s * channels + (channels == 1 ? 0 : c)]);
            if (error > maximum) { maximum = error; }
            square += (double)error * error;
        }
    }
    CHECK(format == ASSET_PCM16 ? maximum == 0 : (maximum < 2500 && sqrt(square / (total * 2U)) < 500));
    CHECK(!asset_audio_begin(&stream, &a, 2));
    int16_t seek[512];
    CHECK(asset_audio_read(&stream, seek, 256) == 256);
    CHECK(!memcmp(seek, decoded + count * 4U, sizeof(seek)));
    printf("audio rate=%u channels=%u codec=%u raw=%u packed=%u max_error=%d rms=%.2f\n", rate, channels, format,
        total * channels * 2U, a.size, maximum, sqrt(square / (total * 2U)));

    uint8_t *bad = malloc(result.size);
    CHECK(bad);
    uint32_t entry_offset = asset_read_u32(result.data + 32U + 80U + 64U);
    struct { uint32_t offset, value; } mutations[] = {
        {8, 1}, {112 + 36, 48000}, {112 + 40, 3}, {112 + 44, 2},
        {112 + 48, 0}, {112 + 52, 0}, {112 + 56, 99}, {112 + 60, 1},
        {entry_offset, ASSET_SKIP}, {entry_offset + 4, 1}, {entry_offset + 8, 0},
        {entry_offset + 8, UINT32_MAX}, {112 + 32, ASSET_IMAGE},
    };
    for (unsigned i = 0; i < sizeof(mutations) / sizeof(mutations[0]); ++i) {
        memcpy(bad, result.data, result.size);
        asset_write_u32(bad + mutations[i].offset, mutations[i].value);
        asset_test_sign(bad);
        asset_pack_t rejected;
        CHECK(asset_pack_open(&rejected, bad, result.size) != ASSET_OK);
        CHECK(!rejected.data && !rejected.count);
    }
    if (format == ASSET_IMA16) {
        for (unsigned field = 2; field <= 3; ++field) {
            memcpy(bad, result.data, result.size);
            bad[entry_offset + 36U + field] = field == 2 ? 89 : 1;
            asset_test_sign(bad);
            CHECK(asset_pack_open(&pack, bad, result.size) == ASSET_ERR_BLOCK);
        }
        if (((count - 1U) * channels) & 1U) {
            memcpy(bad, result.data, result.size);
            uint32_t payload = entry_offset + asset_read_u32(bad + entry_offset + 8);
            uint32_t length = asset_read_u32(bad + entry_offset + 4);
            bad[payload + length - 1U] |= 0xf0U;
            asset_test_sign(bad);
            CHECK(asset_pack_open(&pack, bad, result.size) == ASSET_ERR_BLOCK);
        }
    }
    memcpy(bad, result.data, result.size); bad[result.size - 1] ^= 1;
    CHECK(asset_pack_open(&pack, bad, result.size) == ASSET_ERR_CRC);
    for (size_t n = 0; n < result.size; n += 31) { CHECK(asset_pack_open(&pack, result.data, n) != ASSET_OK); }
    free(bad); free(pcm); free(decoded); free(result.data); free(video.data);
}
static void asset_test_scheduler(void)
{
    asset_av_t a;
    asset_av_begin(&a, 22050, 30, 1);
    CHECK(asset_av_sample(&a, 150) == 110250);
    CHECK(asset_av_due(&a, 1, 150, 734) == -1);
    CHECK(asset_av_due(&a, 1, 150, 735) == 1);
    CHECK(asset_av_due(&a, 1, 150, 1470) == 1); /* one late: render */
    CHECK(asset_av_due(&a, 1, 150, 2205) == 3 && a.dropped == 2);
    CHECK(asset_av_due(&a, 150, 150, 110250) == -1);
    asset_av_present(&a, 3, 2205);
    asset_av_present(&a, 4, 2940 + 441);
    asset_av_present(&a, 5, 3675 - 441);
    CHECK(a.offset_min_us == -20000 && a.offset_max_us == 20000 && a.offset_sum_us == 0);
    asset_av_present(&a, 6, 5145);
    CHECK(a.late == 1 && a.presented == 4);
    asset_av_begin(&a, 44100, 30000, 1001);
    for (uint32_t f = 0; f < 150; ++f) {
        uint32_t deadline = asset_av_sample(&a, f);
        CHECK(asset_av_due(&a, f, 150, deadline) == (int32_t)f);
        if (deadline) { CHECK(asset_av_due(&a, f, 150, deadline - 1U) == -1); }
    }
    asset_entry_t entry = {0}; entry.width = 22050; entry.fps_num = 24; entry.fps_den = 1;
    uint32_t sum = 0;
    for (uint32_t f = 0; f < 120; ++f) { sum += asset_audio_samples(&entry, f); }
    CHECK(sum == 110250);
}
static void asset_test_ima_golden(void)
{
    /* Independent standard IMA vector: index 0, +7,+7 => 0,11,41. */
    uint8_t data[17] = {0};
    asset_write_u32(data, ASSET_ADPCM); asset_write_u32(data + 4, 5); asset_write_u32(data + 8, 12);
    data[16] = 0x77;
    asset_entry_t entry = {0};
    entry.type = ASSET_AUDIO; entry.width = 22050; entry.height = 1; entry.frames = 1;
    entry.fps_num = 7350; entry.fps_den = 1; entry.format = ASSET_IMA16;
    entry.blocks_per_frame = 1; entry.data = data; entry.size = sizeof(data);
    asset_audio_t stream;
    int16_t output[6];
    CHECK(!asset_audio_begin(&stream, &entry, 0));
    CHECK(asset_audio_read(&stream, output, 3) == 3);
    CHECK(output[0] == 0 && output[1] == 0 && output[2] == 11 && output[3] == 11 && output[4] == 41 && output[5] == 41);
}
int main(void)
{
    for (uint32_t rate = 22050; rate <= 44100; rate *= 2) {
        for (uint32_t channels = 1; channels <= 2; ++channels) {
            asset_test_audio(rate, channels, ASSET_PCM16);
            asset_test_audio(rate, channels, ASSET_IMA16);
        }
    }
    asset_test_scheduler();
    asset_test_ima_golden();
    puts("audio codec/parser/scheduler PASS");
    return 0;
}
