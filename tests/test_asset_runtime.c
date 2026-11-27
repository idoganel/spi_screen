#include "asset_runtime.h"
#include <stdio.h>
#include <string.h>
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); return 1; } } while (0)

int main(void)
{
    CHECK(asset_frame_deadline(1, 30, 1) == 33334);
    CHECK(asset_frame_deadline(150, 30, 1) == 5000000);
    CHECK(asset_frame_deadline(30000, 30000, 1001) == 1001000000ULL);
    CHECK(asset_frame_deadline(1000, 0, 1) == 0);
    CHECK(asset_region_fits(ASSET_PSRAM_BASE, ASSET_PSRAM_CAPACITY));
    CHECK(!asset_region_fits(ASSET_PSRAM_BASE - 1, 1));
    CHECK(!asset_region_fits(ASSET_PSRAM_BASE + 1, ASSET_PSRAM_CAPACITY));
    CHECK(!asset_region_fits(UINT32_MAX, 4));
    CHECK(asset_region_fits(ASSET_PSRAM_BASE + ASSET_PSRAM_CAPACITY, 0));
    CHECK(!asset_region_fits(ASSET_PSRAM_BASE + ASSET_PSRAM_CAPACITY + 1, 0));
    /* The host layout has no X2 or Wi-Fi reservation. */
    CHECK(ASSET_PSRAM_RING_RESERVE == 0U &&
          ASSET_PSRAM_CAPACITY == 8U * 1024U * 1024U - 4096U - 64U - ASSET_PSRAM_BENCH_RESERVE);
    asset_pipeline_t pipeline;
    asset_pipeline_begin(&pipeline);
    CHECK(!pipeline.pending && asset_pipeline_buffer(&pipeline) == 0);
    asset_pipeline_sent(&pipeline);
    CHECK(pipeline.pending && asset_pipeline_buffer(&pipeline) == 1);
    /* SKIP does not call sent: the free band stays free. */
    CHECK(asset_pipeline_buffer(&pipeline) == 1);
    asset_pipeline_sent(&pipeline);
    CHECK(asset_pipeline_buffer(&pipeline) == 0);

    uint8_t destination[64], data[32] = {0};
    memset(destination, 0xa5, sizeof(destination));
    asset_upload_t upload;
    CHECK(asset_upload_begin(&upload, destination, sizeof(destination), 65, 0));
    CHECK(!asset_upload_begin(&upload, destination, sizeof(destination), 32, asset_crc32(data, 32)));
    CHECK(asset_upload_chunk(&upload, 0, data, 32, 0) == 1);
    CHECK(destination[0] == 0xa5 && upload.received == 0);
    CHECK(asset_upload_chunk(&upload, 1, data, 32, asset_crc32(data, 32)) == 2);
    CHECK(asset_upload_chunk(&upload, 0, data, 32, asset_crc32(data, 32)) == 0);
    CHECK(asset_upload_chunk(&upload, 0, data, 32, asset_crc32(data, 32)) == 2);
    CHECK(upload.received == 32 && upload.sequence == 1 && destination[32] == 0xa5);
    asset_pack_t pack;
    CHECK(asset_upload_finish(&upload, &pack) == ASSET_ERR_HEADER && !pack.count);

    asset_wire_t wire = {{0}, 0};
    uint8_t packet[44] = {'A', 'P'};
    asset_write_u32(packet + 2, 0); packet[6] = 32;
    memcpy(packet + 8, data, 32);
    asset_write_u32(packet + 40, asset_crc32(data, 32));
    CHECK(!asset_upload_begin(&upload, destination, sizeof(destination), 32, asset_crc32(data, 32)));
    uint32_t seq = 99; unsigned status = 99;
    const uint8_t noise[] = {'?', 'A', '?', 'A', 'P', 0, 0, 0, 0, 0xff, 0xff};
    for (unsigned i = 0; i < sizeof(noise); ++i) { (void)asset_wire_feed(&wire, &upload, noise[i], &seq, &status); }
    int replies = 0;
    for (unsigned i = 0; i < sizeof(packet); ++i) {
        replies += asset_wire_feed(&wire, &upload, packet[i], &seq, &status);
    }
    CHECK(replies == 1 && seq == 0 && status == 0 && upload.received == 32);
    for (unsigned i = 0; i < sizeof(packet); ++i) { (void)asset_wire_feed(&wire, &upload, packet[i], &seq, &status); }
    CHECK(status == 2 && seq == 1 && upload.received == 32);
    memset(&wire, 0, sizeof(wire));
    CHECK(!asset_upload_begin(&upload, destination, sizeof(destination), 32, asset_crc32(data, 32)));
    packet[8] ^= 1;
    for (unsigned i = 0; i < sizeof(packet); ++i) { (void)asset_wire_feed(&wire, &upload, packet[i], &seq, &status); }
    CHECK(status == 1 && !upload.received && destination[32] == 0xa5);
    packet[8] ^= 1;
    for (unsigned i = 0; i < sizeof(packet); ++i) { (void)asset_wire_feed(&wire, &upload, packet[i], &seq, &status); }
    CHECK(status == 0 && upload.received == 32);
    CHECK(!asset_upload_begin(&upload, destination, sizeof(destination), 32, 0));
    CHECK(asset_upload_finish(&upload, &pack) == ASSET_ERR_BOUNDS);
    puts("asset runtime PASS: rational deadlines, ping-pong/SKIP, region bounds, chunk and wire validation");
    return 0;
}
