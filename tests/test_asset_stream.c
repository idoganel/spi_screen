/* X2: streaming playback building blocks. A frame fetched through the reader into a ring
 * slot must decode exactly like the mapped pack; the ring must deliver frames in order
 * for any producer/consumer interleaving, including underruns and loop wrap; and the
 * long-VIDEO limits of the format. */
#include "asset_xfixture.h"
#include "asset_playback.h"
#include "asset_stream.h"
#include "asset_video.h"

/* The firmware with Wi-Fi and xflash: the ring comes off the pack region. */
#if defined(CC35_WIFI) && CC35_WIFI && defined(CC35_XFLASH) && CC35_XFLASH
_Static_assert(ASSET_STREAM_RING_BYTES == 1048576U, "8 slots of 128 KiB");
_Static_assert(ASSET_PSRAM_CAPACITY == 8056768U - 1048576U, "ring carved from the top of the pack region");
#endif
_Static_assert(ASSET_STREAM_SLOT_BYTES >= ASSET_FRAME_MAX_BYTES, "a slot holds the worst-case frame");
_Static_assert(ASSET_FRAME_MAX_BYTES == 115296U, "96 descriptor bytes + 115,200 payload bytes");

typedef struct {
    const uint8_t *data;
    size_t size;
    int calls, fail_at;
    uint32_t bytes, last_bytes;
} test_source_t;

static int test_read(void *context, uint32_t offset, void *dst, size_t bytes)
{
    test_source_t *s = context;
    CHECK((size_t)offset + bytes <= s->size);
    if (s->fail_at >= 0 && s->calls >= s->fail_at) { return -1; }
    ++s->calls;
    memcpy(dst, s->data + offset, bytes);
    s->bytes += (uint32_t)bytes; s->last_bytes = (uint32_t)bytes;
    return 0;
}

typedef struct { uint8_t panel[240U * 240U * 2U]; uint8_t bands[2][ASSET_BAND_BYTES]; uint32_t ticks; } test_panel_t;
static uint32_t test_clock(void *context) { return ++((test_panel_t *)context)->ticks; }
static int test_wait(void *context) { (void)context; return 0; }
static int test_send(void *context, unsigned band, const void *pixels, uint32_t bytes)
{
    memcpy(((test_panel_t *)context)->panel + band * ASSET_BAND_BYTES, pixels, bytes);
    return 0;
}
static asset_playback_io_t test_io(test_panel_t *p)
{
    asset_playback_io_t io = {{p->bands[0], p->bands[1]}, test_clock, test_wait, test_send, p};
    return io;
}

static uint8_t test_scratch[ASSET_MANIFEST_MAX];
static asset_xentry_t test_open(test_source_t *source, const asset_blob_t *blob, const char *name, asset_reader_t *reader)
{
    asset_xpack_t pack;
    asset_xentry_t entry;
    reader->read = test_read; reader->context = source;
    CHECK(asset_xpack_header(reader, (uint32_t)blob->size, &pack) == ASSET_OK);
    CHECK(asset_xpack_manifest(reader, &pack, test_scratch, sizeof(test_scratch)) == ASSET_OK);
    CHECK(asset_xpack_find(reader, &pack, name, &entry) == ASSET_OK);
    return entry;
}

/* Reference: the mapped pack through the same playback code, one panel per frame. */
static uint8_t *test_expected(const asset_blob_t *blob, const char *name, uint32_t *frames)
{
    asset_pack_t pack;
    asset_entry_t e;
    CHECK(asset_pack_open(&pack, blob->data, blob->size) == ASSET_OK && asset_pack_find(&pack, name, &e) == ASSET_OK);
    uint8_t *all = malloc((size_t)e.frames * sizeof(((test_panel_t *)0)->panel));
    static test_panel_t panel;
    memset(&panel, 0, sizeof(panel));
    CHECK(all);
    asset_video_t video;
    asset_pipeline_t pipeline;
    asset_playback_frame_t stats;
    asset_playback_io_t io = test_io(&panel);
    asset_pipeline_begin(&pipeline);
    CHECK(asset_video_begin(&video, &e) == ASSET_OK);
    for (uint32_t f = 0; f < e.frames; ++f) {
        CHECK(!asset_playback_frame(&video, &pipeline, &io, &stats));
        memcpy(all + (size_t)f * sizeof(panel.panel), panel.panel, sizeof(panel.panel));
    }
    *frames = e.frames;
    return all;
}

static void test_assembly(const asset_blob_t *blob, const uint8_t *expected)
{
    test_source_t source = {blob->data, blob->size, 0, -1, 0, 0};
    asset_reader_t reader;
    asset_xentry_t x = test_open(&source, blob, "clip", &reader);
    asset_pack_t pack;
    asset_entry_t e;
    CHECK(asset_pack_open(&pack, blob->data, blob->size) == ASSET_OK && asset_pack_find(&pack, "clip", &e) == ASSET_OK);
    CHECK(x.entry.frames == e.frames && x.entry.size == e.size && x.entry.fps_num == e.fps_num &&
          x.offset == (uint32_t)(e.data - blob->data) && !strcmp(x.entry.name, e.name) && x.entry.data == NULL);
    static uint8_t slot[ASSET_STREAM_SLOT_BYTES];
    static test_panel_t panel;
    memset(&panel, 0, sizeof(panel));
    asset_pipeline_t pipeline;
    asset_pipeline_begin(&pipeline);
    asset_playback_io_t io = test_io(&panel);
    unsigned codecs[3] = {0, 0, 0};
    for (uint32_t f = 0; f < e.frames; ++f) {
        uint32_t used = 0;
        source.calls = 0; source.bytes = 0;
        CHECK(asset_xpack_frame(&reader, &x, f, slot, sizeof(slot), &used) == ASSET_OK);
        /* One small read for the descriptors, one large read for the whole payload. */
        CHECK(source.calls <= 2 && used >= ASSET_FRAME_DESC_BYTES && used <= ASSET_FRAME_MAX_BYTES);
        CHECK(source.calls == 1 || source.last_bytes == used - ASSET_FRAME_DESC_BYTES);
        asset_entry_t view = x.entry;
        view.frames = 1; view.data = slot; view.size = used;
        for (uint32_t b = 0; b < 8; ++b) {
            asset_block_t a, c;
            CHECK(asset_entry_block(&e, f, b, &a) == ASSET_OK && asset_entry_block(&view, 0, b, &c) == ASSET_OK);
            CHECK(a.codec == c.codec && a.size == c.size && a.raw_size == c.raw_size);
            CHECK(c.data >= slot + ASSET_FRAME_DESC_BYTES && c.data + c.size <= slot + used);
            CHECK(!memcmp(a.data, c.data, a.size));
            ++codecs[a.codec];
        }
        asset_video_t video;
        asset_playback_frame_t stats;
        CHECK(asset_video_begin(&video, &view) == ASSET_OK && !asset_playback_frame(&video, &pipeline, &io, &stats));
        CHECK(!memcmp(panel.panel, expected + (size_t)f * sizeof(panel.panel), sizeof(panel.panel)));
    }
    /* The fixture really covers every codec, otherwise the comparison proves little. */
    CHECK(codecs[ASSET_SKIP] > 40 && codecs[ASSET_LZ4] > 100 && codecs[ASSET_RAW] > 8);
    asset_xpack_frame(&reader, &x, 0, slot, sizeof(slot), &(uint32_t){0});
    CHECK(asset_xpack_frame(&reader, &x, e.frames, slot, sizeof(slot), &(uint32_t){0}) == ASSET_ERR_ARGUMENT);
    CHECK(asset_xpack_frame(&reader, &x, 0, slot, 100, &(uint32_t){0}) == ASSET_ERR_ARGUMENT);
    CHECK(asset_xpack_frame(&reader, &x, 0, slot, 120, &(uint32_t){0}) == ASSET_ERR_BOUNDS);   /* payload cannot fit */
    printf("assembly: %u frames match the mapped decoder (skip/lz4/raw blocks %u/%u/%u)\n", e.frames, codecs[0], codecs[1], codecs[2]);
}

static uint32_t test_rand(uint32_t *state) { return xfixture_random(state); }

static void test_ring(const asset_blob_t *blob, const uint8_t *expected, uint32_t frames)
{
    static uint8_t ring[ASSET_STREAM_RING_BYTES];
    static test_panel_t panel;
    for (unsigned schedule = 0; schedule < 6; ++schedule) {
        test_source_t source = {blob->data, blob->size, 0, -1, 0, 0};
        asset_reader_t reader;
        asset_xentry_t x = test_open(&source, blob, "clip", &reader);
        source.bytes = 0;
        asset_stream_t s;
        uint32_t loops = 3, total = frames * loops, random = 0x9e3779b9U + schedule, consumed = 0, underruns = 0;
        CHECK(asset_stream_begin(&s, &reader, &x, loops, ring) == ASSET_OK && s.total == total);
        CHECK(asset_stream_free_slots(&s) == ASSET_STREAM_SLOTS && asset_stream_ready(&s) == 0);
        asset_entry_t view;
        CHECK(asset_stream_peek(&s, &view) == ASSET_ERR_ARGUMENT);
        memset(&panel, 0, sizeof(panel));
        asset_pipeline_t pipeline;
        asset_pipeline_begin(&pipeline);
        asset_playback_io_t io = test_io(&panel);
        if (schedule == 0) {
            /* Prefill: the producer fills every slot, then is refused. */
            for (unsigned i = 0; i < ASSET_STREAM_SLOTS; ++i) { CHECK(asset_stream_produce(&s) == ASSET_OK); }
            CHECK(asset_stream_free_slots(&s) == 0 && asset_stream_ready(&s) == ASSET_STREAM_SLOTS);
            CHECK(asset_stream_produce(&s) == ASSET_ERR_ARGUMENT && s.error == ASSET_OK && s.produced == ASSET_STREAM_SLOTS);
        }
        while (consumed < total) {
            /* 0 and 2 keep the ring supplied, 1 starves the consumer, 3..5 are random. */
            unsigned produce_bias = schedule == 0 ? 1 + test_rand(&random) % 9 : schedule == 1 ? test_rand(&random) % 2 :
                schedule == 2 ? 9 : test_rand(&random) % 4;
            for (unsigned i = 0; i < produce_bias; ++i) {
                if (asset_stream_more(&s) && asset_stream_free_slots(&s)) { CHECK(asset_stream_produce(&s) == ASSET_OK); }
            }
            if (!asset_stream_ready(&s)) {
                /* The platform would block here: this is an underrun. */
                ++underruns;
                CHECK(asset_stream_more(&s) && asset_stream_free_slots(&s) == ASSET_STREAM_SLOTS);
                CHECK(asset_stream_produce(&s) == ASSET_OK);
            }
            CHECK(asset_stream_peek(&s, &view) == ASSET_OK && view.frames == 1 && view.blocks_per_frame == 8);
            /* While the frame is being decoded the producer may refill the other slots,
             * but never the one in use. */
            static uint8_t held[ASSET_STREAM_SLOT_BYTES];
            memcpy(held, view.data, view.size);
            if (schedule != 1 && test_rand(&random) % 3 == 0) {
                while (asset_stream_more(&s) && asset_stream_free_slots(&s)) { CHECK(asset_stream_produce(&s) == ASSET_OK); }
                CHECK(!memcmp(held, view.data, view.size));
                CHECK(asset_stream_free_slots(&s) == 0 || !asset_stream_more(&s));
            }
            asset_video_t video;
            asset_playback_frame_t stats;
            CHECK(asset_video_begin(&video, &view) == ASSET_OK && !asset_playback_frame(&video, &pipeline, &io, &stats));
            CHECK(!memcmp(panel.panel, expected + (size_t)(consumed % frames) * sizeof(panel.panel), sizeof(panel.panel)));
            asset_stream_release(&s);
            ++consumed;
            CHECK(s.consumed == consumed && s.produced >= consumed && s.produced - consumed <= ASSET_STREAM_SLOTS);
        }
        CHECK(!asset_stream_more(&s) && asset_stream_ready(&s) == 0 && s.fetched == total && s.error == ASSET_OK);
        CHECK(asset_stream_produce(&s) == ASSET_ERR_ARGUMENT);
        asset_stream_release(&s);                     /* releasing nothing is harmless */
        CHECK(s.consumed == total);
        if (schedule == 1) { CHECK(underruns > 0); }
        if (schedule == 0 || schedule == 2) { CHECK(underruns == 0); }
        /* Two reads per frame at most; bytes are counted for the playback report. */
        CHECK(s.reads <= 2U * total && s.bytes_read == source.bytes);
        printf("ring schedule %u: %u frames in order over %u loops, underruns %u, flash bytes %u\n", schedule, total, loops, underruns, s.bytes_read);
    }
}

static void test_failures(const asset_blob_t *blob)
{
    static uint8_t ring[ASSET_STREAM_RING_BYTES];
    asset_stream_t s;
    asset_entry_t view;
    /* The flash fails in the middle of frame 3: frames 0..2 stay deliverable, the error is sticky. */
    test_source_t source = {blob->data, blob->size, 0, -1, 0, 0};
    asset_reader_t reader;
    asset_xentry_t x = test_open(&source, blob, "clip", &reader);
    source.fail_at = 7; source.calls = 0;
    CHECK(asset_stream_begin(&s, &reader, &x, 1, ring) == ASSET_OK);
    unsigned delivered = 0;
    asset_error_t error = ASSET_OK;
    while (error == ASSET_OK && delivered < 8) { error = asset_stream_produce(&s); delivered += error == ASSET_OK; }
    CHECK(error == ASSET_ERR_IO && s.error == ASSET_ERR_IO && asset_stream_ready(&s) == delivered && delivered >= 2 && delivered < 8);
    CHECK(asset_stream_produce(&s) == ASSET_ERR_IO && asset_stream_ready(&s) == delivered);
    CHECK(asset_stream_peek(&s, &view) == ASSET_OK);
    asset_stream_release(&s);
    CHECK(asset_stream_ready(&s) == delivered - 1);
    /* A fresh stream starts clean. */
    source.fail_at = -1;
    CHECK(asset_stream_begin(&s, &reader, &x, 1, ring) == ASSET_OK && s.error == ASSET_OK && asset_stream_produce(&s) == ASSET_OK);

    /* Damaged descriptors are refused before anything is published. */
    asset_pack_t pack;
    asset_entry_t e;
    CHECK(asset_pack_open(&pack, blob->data, blob->size) == ASSET_OK && asset_pack_find(&pack, "clip", &e) == ASSET_OK);
    uint32_t region = (uint32_t)(e.data - blob->data);
    struct { uint32_t frame, band, field, value; asset_error_t expected; } cases[] = {
        {5, 3, 0, 9, ASSET_ERR_BLOCK},                 /* unknown codec */
        {0, 0, 0, ASSET_SKIP, ASSET_ERR_BLOCK},        /* frame 0 cannot skip */
        {4, 1, 8, 12345, ASSET_ERR_BOUNDS},            /* payload not contiguous */
        {4, 1, 4, 200000, ASSET_ERR_BOUNDS},           /* stored size beyond the frame */
        {2, 7, 0, ASSET_RAW, ASSET_ERR_BLOCK},         /* RAW with a size other than the 2-row band's 960 */
        {6, 2, 0, ASSET_LZ4, ASSET_ERR_BLOCK},         /* LZ4 block of size 0 or >= raw */
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        uint8_t *bad = malloc(blob->size);
        CHECK(bad);
        memcpy(bad, blob->data, blob->size);
        uint32_t at = region + (cases[i].frame * 8U + cases[i].band) * ASSET_BLOCK_SIZE + cases[i].field;
        if (i == 5) { asset_write_u32(bad + at + 4, 0); }
        asset_write_u32(bad + at, cases[i].value);
        test_source_t src = {bad, blob->size, 0, -1, 0, 0};
        asset_reader_t r = {test_read, &src};
        asset_xentry_t bx = x;
        CHECK(asset_stream_begin(&s, &r, &bx, 1, ring) == ASSET_OK);
        error = ASSET_OK;
        for (unsigned f = 0; f < 8 && error == ASSET_OK; ++f) { error = asset_stream_produce(&s); }
        if (error != cases[i].expected) { fprintf(stderr, "case %u: got %s\n", i, asset_error_string(error)); }
        CHECK(error == cases[i].expected && s.error == error && asset_stream_ready(&s) == cases[i].frame);
        free(bad);
    }
}

static void test_long_limits(void)
{
    /* A record straight out of a real pack, then edited: only the VIDEO rules changed. */
    asset_blob_t blob = xfixture_video("clip", 160, 30);                 /* 5.33 s: refused before X2 */
    asset_pack_t pack;
    CHECK(asset_pack_open(&pack, blob.data, blob.size) == ASSET_OK && pack.count == 1);
    asset_entry_t e;
    asset_entry_decode(blob.data + 32, &e);
    CHECK(e.frames == 160 && asset_entry_check(&e, 1) == ASSET_OK);
    struct { uint32_t frames, num, den; int ok; } cases[] = {
        {150, 30, 1, 1}, {151, 30, 1, 1}, {900, 30, 1, 1}, {18000, 30, 1, 1}, {18001, 30, 1, 0}, {0, 30, 1, 0},
        {18000, 15, 1, 1}, {18000, 1, 1, 1}, {600, 30000, 1000, 1}, {600, 31, 1, 0}, {600, 61, 2, 0}, {600, 60, 2, 1},
        {600, 120, 1, 0}, {600, 0, 1, 0}, {600, 30, 0, 0},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        asset_entry_t t = e;
        t.frames = cases[i].frames; t.fps_num = cases[i].num; t.fps_den = cases[i].den;
        CHECK((asset_entry_check(&t, 1) == ASSET_OK) == cases[i].ok);
    }
    /* The other VIDEO rules are unchanged. */
    asset_entry_t t = e;
    t.width = 239; CHECK(asset_entry_check(&t, 1) == ASSET_ERR_ENTRY);
    t = e; t.height = 120; CHECK(asset_entry_check(&t, 1) == ASSET_ERR_ENTRY);
    t = e; t.format = ASSET_RGB565; CHECK(asset_entry_check(&t, 1) == ASSET_ERR_ENTRY);
    t = e; t.flags = 1; CHECK(asset_entry_check(&t, 1) == ASSET_ERR_ENTRY);
    /* A long entry survives the whole mapped path and the windowed scan. */
    asset_entry_t mapped;
    CHECK(asset_pack_find(&pack, "clip", &mapped) == ASSET_OK && mapped.frames == 160);
    asset_blob_t longer = xfixture_video("clip", 400, 20);               /* 20 s */
    CHECK(asset_pack_open(&pack, longer.data, longer.size) == ASSET_OK);
    test_source_t source = {longer.data, longer.size, 0, -1, 0, 0};
    asset_reader_t reader = {test_read, &source};
    asset_xpack_t xp;
    static uint8_t window[16320];
    asset_xscan_t scan;
    CHECK(asset_xpack_header(&reader, (uint32_t)longer.size, &xp) == ASSET_OK);
    CHECK(asset_xpack_manifest(&reader, &xp, test_scratch, sizeof(test_scratch)) == ASSET_OK);
    CHECK(asset_xpack_scan(&reader, &xp, test_scratch, window, sizeof(window),
        ASSET_XSCAN_PACK_CRC | ASSET_XSCAN_PLAIN_CRC | ASSET_XSCAN_ENTRIES, &scan) == ASSET_OK);
    CHECK(scan.plain_crc == asset_crc32(longer.data, longer.size));
    /* Any window size gives the same answer (cuts through the CRC field and entry edges). */
    for (size_t w = 1024; w < 1100; w += 13) {
        CHECK(asset_xpack_scan(&reader, &xp, test_scratch, window, w, ASSET_XSCAN_PACK_CRC | ASSET_XSCAN_PLAIN_CRC | ASSET_XSCAN_ENTRIES, &scan) == ASSET_OK);
        CHECK(scan.plain_crc == asset_crc32(longer.data, longer.size));
    }
    CHECK(asset_xpack_scan(&reader, &xp, test_scratch, window, 512, ASSET_XSCAN_PACK_CRC, &scan) == ASSET_ERR_ARGUMENT);
    printf("long VIDEO: 160 frames @30 (5.33 s) and 400 frames @20 (20 s) open; 18000 frames accepted, 18001 refused; %zu B / %zu B\n", blob.size, longer.size);
    free(blob.data); free(longer.data);
}

int main(void)
{
    asset_blob_t blob = xfixture_video("clip", 90, 15);                  /* 6 s: beyond the old 5 s cap */
    uint32_t frames;
    uint8_t *expected = test_expected(&blob, "clip", &frames);
    test_assembly(&blob, expected);
    test_ring(&blob, expected, frames);
    test_failures(&blob);
    test_long_limits();
    free(expected); free(blob.data);
    puts("Streaming frame assembly, ring order/underrun/wrap, failures and long VIDEO limits PASS");
    return 0;
}
