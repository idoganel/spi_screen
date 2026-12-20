#include "asset_http.h"
#include "siv_ota.h"
#include "siv_soft.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Intercept begin to check the selected mode independently of FWU calls. */
#define siv_update_begin siv_update_begin_real
#include "siv_update.c"
#undef siv_update_begin

#define CHECK(x) do { if (!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while (0)

void asset_pack_crc_feed(asset_pack_crcs_t *crcs, const uint8_t *data, uint32_t begin, uint32_t end)
{
    (void)crcs;
    (void)data;
    (void)begin;
    (void)end;
    CHECK(!"OTA streamed an asset pack");
}

asset_error_t asset_pack_open_with_crcs(asset_pack_t *pack, const void *data, size_t size,
                                        const asset_pack_crcs_t *crcs)
{
    (void)crcs;
    (void)pack;
    (void)data;
    (void)size;
    CHECK(!"OTA parsed an asset pack");
    return ASSET_ERR_BOUNDS;
}

static const char *test_fwu_trap(void *arg, const siv_container *container)
{
    (void)arg;
    (void)container;
    CHECK(!"verify called FWU");
    return "fwu";
}

static int install_mode, disconnect_during_start;
static char calls[16];
static size_t call_count;

static int test_call(char code)
{
    CHECK(call_count + 1 < sizeof(calls));
    calls[call_count++] = code;
    calls[call_count] = '\0';
    return 0;
}

const char *siv_update_begin(siv_update *u, const uint8_t *header, size_t header_len, uint64_t file_len,
                             const siv_backend *backend, const uint8_t key[SIV_KEY],
                             uint8_t *buffer, size_t capacity, const siv_fwu *fwu)
{
    static const siv_fwu fake = {.manifest_len = 1, .preflight = test_fwu_trap};
    if (!install_mode && fwu) { fwu = &fake; }
    return siv_update_begin_real(u, header, header_len, file_len, backend, key, buffer, capacity, fwu);
}

enum { CHUNK = SIV_OTA_CHUNK, RECORD = CHUNK + SIV_BLOCK, PLAIN = 2 * CHUNK + 17,
       WIRE = SIV_HEADER_BYTES + 3 * SIV_BLOCK + PLAIN };
static uint8_t fixture[WIRE], other[WIRE], damaged[WIRE + RECORD];
static siv_soft soft;
static siv_backend backend;
static siv_ota_stream stream;
static _Alignas(4) uint8_t record[CHUNK];
static const siv_ops *soft_ops;
static unsigned headers, payloads, updates;
static int fail_payload;

static int test_update(void *state, const uint8_t *data, size_t n)
{
    ++updates;
    if (n == SIV_HEADER_BYTES - SIV_BLOCK) { ++headers; }
    if (n == CHUNK - SIV_BLOCK) {
        ++payloads;
        if (fail_payload) { return SIV_ERROR; }
    }
    return soft_ops->cmac_update(state, data, n);
}

static const char *test_preflight(void *state, const siv_container *c)
{
    (void)state;
    CHECK(c->plaintext_len == PLAIN);
    test_call('p');
    return NULL;
}

static const char *test_manifest(void *state, const siv_container *c, const uint8_t *manifest)
{
    (void)state;
    CHECK(c->plaintext_len == PLAIN && !memcmp(manifest, "\0\1\2\3", 4));
    test_call('v');
    return NULL;
}

static int test_start(void *state, const uint8_t *manifest, size_t n)
{
    (void)state;
    CHECK(n == 4 && !memcmp(manifest, "\0\1\2\3", n) && !strcmp(calls, "pv"));
    test_call('s');
    return disconnect_during_start;
}

static int test_write(void *state, size_t offset, const uint8_t *data, size_t n)
{
    (void)state;
    const uint8_t *plain = backend.record ? record : stream.data;
    CHECK(stream.update.next < 3 && n && data == plain + (stream.update.next ? 0 : 4));
    size_t chunk = stream.update.next;
    CHECK(offset == (chunk ? chunk * CHUNK : 4));
    CHECK(n == (chunk == 0 ? CHUNK - 4u : chunk == 1 ? CHUNK : 17u));
    for (size_t i = 0; i < n; ++i) { CHECK(data[i] == (uint8_t)((offset + i) % CHUNK + chunk)); }
    return test_call('w');
}

static int test_finish(void *state) { (void)state; CHECK(!strcmp(calls, "pvswww")); return test_call('f'); }
static int test_install(void *state) { (void)state; CHECK(!strcmp(calls, "pvswwwf")); return test_call('i'); }
static int test_cancel(void *state) { (void)state; return test_call('x'); }
static int test_clean(void *state) { (void)state; return test_call('c'); }

static void test_begin(uint32_t length)
{
    static const siv_fwu fwu = {NULL, 4, test_preflight, test_manifest, test_start, test_write,
                                test_finish, test_install, test_cancel, test_clean};
    siv_ota_begin(&stream, length);
    headers = payloads = updates = 0;
    stream.fwu = install_mode ? &fwu : NULL;
    call_count = 0;
    calls[0] = '\0';
}

static void test_calls(const char *expected) { CHECK(!strcmp(calls, install_mode ? expected : "")); }

static uint32_t test_now(void)
{
    static uint32_t now = UINT32_MAX - 1u;
    return ++now;
}

static size_t test_make(uint8_t *wire, uint32_t bytes, uint32_t chunk, uint8_t id)
{
    const uint8_t file_id[16] = {id};
    CHECK(!siv_container_header(wire, bytes, chunk, (siv_version){0, 1, 0, 0}, file_id));
    uint32_t count = 1 + (bytes - 1) / chunk;
    size_t offset = SIV_HEADER_BYTES;
    uint8_t plain[SIV_OTA_CHUNK];
    for (uint32_t i = 0; i < count; ++i) {
        size_t len = bytes < chunk ? bytes : chunk;
        CHECK(len <= sizeof(plain));
        for (size_t j = 0; j < len; ++j) { plain[j] = (uint8_t)(j + i); }
        uint8_t position[8];
        siv_container_ad(position, i, count);
        const uint8_t *ad[] = {wire, position};
        const size_t sizes[] = {SIV_HEADER_BYTES, sizeof(position)};
        CHECK(!siv_encrypt(&backend, siv_demo_key, ad, sizes, 2, plain, wire + offset + SIV_BLOCK,
                           len, wire + offset));
        offset += SIV_BLOCK + len;
        bytes -= (uint32_t)len;
    }
    return offset;
}

static const char *test_feed(const uint8_t *wire, size_t count)
{
    const char *reason = siv_ota_feed(&stream, &backend, wire, count, test_now);
    static const uint8_t zero[CHUNK] = {0};
    CHECK(!memcmp(record, zero, sizeof(record)));
    return reason;
}

static void test_wiped(void)
{
    for (size_t i = 0; i < sizeof(stream.data); ++i) { CHECK(!stream.data[i]); }
    for (size_t i = 0; i < sizeof(stream.tag); ++i) { CHECK(!stream.tag[i]); }
    for (size_t i = 0; i < sizeof(stream.header); ++i) {
        CHECK(!stream.header[i] && !stream.update.header[i]);
    }
}

static void test_fail(const uint8_t *wire, size_t count, size_t length, const char *reason, uint32_t chunks)
{
    test_begin((uint32_t)length);
    (void)test_feed(wire, count);
    const char *actual = siv_ota_end(&stream, NULL);
    CHECK(actual && (!reason || !strcmp(actual, reason)));
    CHECK(stream.update.next == chunks);
    if (chunks) {
        test_calls(chunks == 1 ? "pvswxc" : "pvswwxc");
    } else if (call_count) {
        test_calls("p"); /* Only the read-only preflight can precede chunk zero. */
    }
    CHECK(test_feed(fixture, WIRE) == actual);
    test_wiped();
}

static void test_split(void)
{
    for (uint32_t seed = 0; seed <= 1000; ++seed) {
        backend.record = seed & 1u ? NULL : record;
        uint32_t random = seed;
        uint8_t request_bytes[128 + WIRE];
        int header = snprintf((char *)request_bytes, sizeof(request_bytes),
                              "POST /ota/%s HTTP/1.1\r\nContent-Length: %u\r\n\r\n",
                              install_mode ? "install" : "verify", (unsigned)WIRE);
        CHECK(header > 0 && header < 128);
        memcpy(request_bytes + header, fixture, WIRE);
        size_t size = (size_t)header + WIRE;
        asset_http_t request;
        asset_http_init(&request);
        for (size_t offset = 0; offset < size;) {
            random = random * 1664525u + 1013904223u;
            size_t n = seed ? 1 + random % (3 * RECORD) : offset == 0 ? SIV_HEADER_BYTES : RECORD;
            if (seed == 1) { n = 1; }
            if (n > size - offset) { n = size - offset; }
            size_t consumed = 0;
            if (!request.ready) {
                CHECK(!asset_http_headers(&request, request_bytes + offset, n, &consumed, 0));
                if (request.ready) {
                    CHECK(request.route == (install_mode ? ASSET_HTTP_OTA_INSTALL : ASSET_HTTP_OTA_VERIFY));
                    test_begin(request.length);
                }
            }
            if (request.ready) { CHECK(!test_feed(request_bytes + offset + consumed, n - consumed)); }
            offset += n;
        }
        CHECK(headers == 1 && payloads == 2 && updates == 3);
        CHECK(!siv_ota_end(&stream, NULL));
        CHECK(stream.bytes == PLAIN && stream.update.next == 3);
        CHECK(stream.crypto_us == 3 && stream.slowest_us == 1);
        test_calls("pvswwwfi");
        test_wiped();
    }
}

static void test_corruption(void)
{
    /* For each truncation, test both a short Content-Length and EOF with the
     * original length. Reuse authenticated prefixes to avoid repeating AES. */
    for (size_t cut = 0; cut < WIRE; ++cut) { test_fail(fixture, cut, cut, NULL, 0); }
    siv_ota_stream checkpoint;
    test_begin(WIRE);
    for (size_t at = 0, n = SIV_HEADER_BYTES; at < WIRE; at += n, n = RECORD) {
        if (n > WIRE - at) { n = WIRE - at; }
        checkpoint = stream;
        size_t checkpoint_calls = call_count;
        for (size_t tail = 0; tail < n; ++tail) {
            stream = checkpoint;
            call_count = checkpoint_calls;
            calls[call_count] = '\0';
            CHECK(!test_feed(fixture + at, tail));
            CHECK(!strcmp(siv_ota_end(&stream, NULL), "size"));
            CHECK(stream.update.next == checkpoint.update.next);
            test_wiped();
        }
        stream = checkpoint;
        call_count = checkpoint_calls;
        calls[call_count] = '\0';
        CHECK(!test_feed(fixture + at, n));
    }
    CHECK(!siv_ota_end(&stream, NULL));
    memcpy(damaged, fixture, WIRE);
    damaged[WIRE] = 0;
    test_fail(damaged, WIRE + 1, WIRE + 1, "container", 0);
    test_begin(WIRE);
    CHECK(!test_feed(damaged, WIRE));
    CHECK(!strcmp(test_feed(damaged + WIRE, 1), "size"));
    test_calls("pvswwwxc");
    test_wiped();

    for (size_t i = 0; i < SIV_HEADER_BYTES; ++i) {
        memcpy(damaged, fixture, WIRE);
        damaged[i] ^= 1;
        test_fail(damaged, WIRE, WIRE, NULL, 0);
    }
    CHECK(test_make(other, PLAIN, CHUNK, 2) == WIRE);
    for (size_t i = 0; i < 3; ++i) {
        size_t at = SIV_HEADER_BYTES + i * RECORD;
        size_t n = i == 2 ? WIRE - at : RECORD;
        memcpy(damaged, fixture, WIRE);
        damaged[at] ^= 1;
        test_fail(damaged, WIRE, WIRE, "tag", (uint32_t)i);
        damaged[at] ^= 1;
        damaged[at + SIV_BLOCK] ^= 1;
        test_fail(damaged, WIRE, WIRE, "tag", (uint32_t)i);
        memcpy(damaged + at, other + at, n);
        test_fail(damaged, WIRE, WIRE, "tag", (uint32_t)i);
    }
    memcpy(damaged, other, SIV_HEADER_BYTES);
    memcpy(damaged + SIV_HEADER_BYTES, fixture + SIV_HEADER_BYTES, WIRE - SIV_HEADER_BYTES);
    test_fail(damaged, WIRE, WIRE, "tag", 0);
    memcpy(damaged, fixture, WIRE);
    memcpy(damaged + SIV_HEADER_BYTES, fixture + SIV_HEADER_BYTES + RECORD, RECORD);
    memcpy(damaged + SIV_HEADER_BYTES + RECORD, fixture + SIV_HEADER_BYTES, RECORD);
    test_fail(damaged, WIRE, WIRE, "tag", 0);
    memcpy(damaged + SIV_HEADER_BYTES, fixture + SIV_HEADER_BYTES, RECORD);
    test_fail(damaged, WIRE, WIRE, "tag", 1);
    memmove(damaged + SIV_HEADER_BYTES + RECORD, fixture + SIV_HEADER_BYTES, WIRE - SIV_HEADER_BYTES);
    test_fail(damaged, WIRE + RECORD, WIRE + RECORD, "container", 0);
    size_t small = test_make(other, 37, 8192, 7);
    test_fail(other, small, small, "chunk", 0);
    test_begin(WIRE);
    CHECK(!test_feed(fixture, WIRE));
    CHECK(!siv_ota_end(&stream, NULL));
    test_calls("pvswwwfi");
    test_wiped();
}

static void test_disconnect(void)
{
    fail_payload = 1;
    test_fail(fixture, WIRE, WIRE, "crypto", 0);
    fail_payload = 0;
    test_begin(WIRE);
    CHECK(!test_feed(fixture, SIV_HEADER_BYTES + RECORD + 5));
    CHECK(!strcmp(siv_ota_end(&stream, "disconnect"), "disconnect"));
    test_calls("pvswxc");
    test_wiped();

    disconnect_during_start = 1;
    test_begin(WIRE);
    CHECK(!strcmp(test_feed(fixture, SIV_HEADER_BYTES + RECORD), "start"));
    test_calls("pvsxc");
    test_wiped();
    disconnect_during_start = 0;

    test_begin(WIRE);
    CHECK(!test_feed(fixture, WIRE));
    CHECK(!siv_ota_end(&stream, NULL));
    test_calls("pvswwwfi");
    test_wiped();
}

static void test_pacing(void)
{
    const uint32_t rates[] = {0, 125, 250, 1000};
    for (size_t i = 0; i < sizeof(rates) / sizeof(*rates); ++i) {
        uint32_t rate = rates[i], origin = UINT32_MAX - 5000u, clock = origin;
        siv_ota_rate bucket;
        siv_ota_rate_init(&bucket, rate, clock);
        uint32_t bytes = 0;
        for (unsigned read = 0; read < 2000; ++read) {
            uint32_t wait = siv_ota_wait_us(&bucket, SIV_OTA_BURST, clock);
            while (wait) {
                CHECK(rate);
                clock += ((wait + 999u) / 1000u + 1u) * 1000u;
                wait = siv_ota_wait_us(&bucket, SIV_OTA_BURST, clock);
            }
            uint32_t n = read % 2 ? SIV_OTA_BURST : 713;
            siv_ota_charge(&bucket, n);
            bytes += n;
        }
        if (rate) {
            CHECK(clock < origin);
            unsigned average = (unsigned)((uint64_t)bytes * 1000u / (clock - origin));
            CHECK(average * 100u >= rate * 95u && average * 100u <= rate * 105u);
        } else {
            CHECK(clock == origin);
        }
    }
}

static asset_http_t test_request(const char *wire)
{
    asset_http_t r;
    asset_http_init(&r);
    for (; *wire && !r.ready && !r.error; ++wire) {
        size_t consumed;
        (void)asset_http_headers(&r, wire, 1, &consumed, 10000);
        CHECK(consumed == 1);
    }
    return r;
}

static void test_http(void)
{
    /* Video has no exclusion bit: its reader does not own the HTTP worker or
     * the pack writer. Those two states still exclude a second transfer. */
    CHECK(!siv_ota_verify_guard(0, 0, 1));
    CHECK(!strcmp(siv_ota_verify_guard(1, 0, 1), "busy"));
    CHECK(!strcmp(siv_ota_verify_guard(0, 1, 1), "busy"));
    CHECK(!strcmp(siv_ota_verify_guard(0, 0, 0), "wifi"));
    asset_http_t r = test_request("POST /ota/verify?rate=0 HTTP/1.1\r\nContent-Length: 81\r\n\r\n");
    CHECK(r.ready && r.route == ASSET_HTTP_OTA_VERIFY && r.length == 81 && r.has_rate && !r.rate);
    r = test_request("POST /ota/verify HTTP/1.1\r\nContent-Length: 81\r\n\r\n");
    CHECK(r.ready && !r.has_rate);
    CHECK(test_request("POST /ota/verify?rate=1&rate=2 HTTP/1.1\r\n\r\n").error == 400);
    CHECK(test_request("POST /ota/verify?rate=4294967296 HTTP/1.1\r\n\r\n").error == 400);
    CHECK(test_request("POST /ota/verify HTTP/1.1\r\n\r\n").error == 411);
    CHECK(test_request("POST /ota/verify HTTP/1.1\r\nContent-Length: 4294967295\r\n\r\n").error == 413);
    CHECK(test_request("POST /ota/verify HTTP/1.1\r\nContent-Length: 80\r\n\r\n").error == 400);
    CHECK(test_request("POST /ota/verify HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n").error == 400);
    static const struct {
        const char *request;
        asset_http_route_t parsed;
        siv_ota_route route;
        const char *reason[5];
    } routes[] = {
        {"POST /ota/verify HTTP/1.1\r\nContent-Length: 81\r\n\r\n", ASSET_HTTP_OTA_VERIFY, OTA_ROUTE_VERIFY,
         {NULL, "busy", "reboot_pending", "reboot_pending", NULL}},
        {"POST /ota/install?rate=125 HTTP/1.1\r\nContent-Length: 81\r\n\r\n", ASSET_HTTP_OTA_INSTALL, OTA_ROUTE_INSTALL,
         {NULL, "busy", "reboot_pending", "reboot_pending", "trial"}},
        {"GET /ota/status HTTP/1.1\r\n\r\n", ASSET_HTTP_OTA_STATUS, OTA_ROUTE_STATUS,
         {NULL, NULL, NULL, NULL, NULL}},
        {"POST /ota/accept HTTP/1.1\r\nContent-Length: 0\r\n\r\n", ASSET_HTTP_OTA_ACCEPT, OTA_ROUTE_ACCEPT,
         {"no_trial", "busy", "reboot_pending", "reboot_pending", NULL}},
        {"POST /ota/reject HTTP/1.0\r\n\r\n", ASSET_HTTP_OTA_REJECT, OTA_ROUTE_REJECT,
         {"no_trial", "busy", "reboot_pending", "reboot_pending", NULL}},
        {"POST /ota/reboot HTTP/1.1\r\n\r\n", ASSET_HTTP_OTA_REBOOT, OTA_ROUTE_REBOOT,
         {"no_reboot_pending", "busy", NULL, NULL, "no_reboot_pending"}},
    };
    for (size_t i = 0; i < sizeof(routes) / sizeof(*routes); ++i) {
        r = test_request(routes[i].request);
        CHECK(r.ready && r.route == routes[i].parsed);
        for (unsigned state = OTA_IDLE; state <= OTA_TRIAL; ++state) {
            const char *actual = siv_ota_route_guard(routes[i].route, (siv_ota_state)state);
            const char *expected = routes[i].reason[state];
            CHECK(expected ? actual && !strcmp(expected, actual) : !actual);
        }
    }
    CHECK(test_request("GET /ota/install HTTP/1.1\r\n\r\n").error == 404);
    CHECK(test_request("POST /ota/accept?rate=1 HTTP/1.1\r\n\r\n").error == 404);
    CHECK(test_request("POST /ota/accept HTTP/1.1\r\nContent-Length: 1\r\n\r\n").error == 400);
    CHECK(!siv_update_accept_guard(1, 0, 0, 0));
    CHECK(!strcmp(siv_update_accept_guard(1, 0, 1, 0), "otp_major"));
    CHECK(!strcmp(siv_update_accept_guard(0, 0, 0, 0), "no_trial"));
    CHECK(!strcmp(siv_update_accept_guard(1, 1, 0, 0), "reboot_pending"));
#ifdef CC35_OTA_SLOT_KB
    /* O1c, 16 MB product build: the HTTP limits follow the generated vendor slot, and the product's
     * own routes are still parsed next to the OTA ones. */
    /* Pre-erase: same exclusions as install (never during a transfer, a staged/pending reboot or a trial,
     * where the inactive slot holds the rollback image), and no query string or body. */
    r = test_request("POST /ota/erase HTTP/1.1\r\n\r\n");
    CHECK(r.ready && r.route == ASSET_HTTP_OTA_ERASE);
    static const char *const erase_reason[5] = {NULL, "busy", "reboot_pending", "reboot_pending", "trial"};
    for (unsigned state = OTA_IDLE; state <= OTA_TRIAL; ++state) {
        const char *actual = siv_ota_route_guard(OTA_ROUTE_ERASE, (siv_ota_state)state);
        CHECK(erase_reason[state] ? actual && !strcmp(erase_reason[state], actual) : !actual);
    }
    CHECK(test_request("GET /ota/erase HTTP/1.1\r\n\r\n").error == 404);
    CHECK(test_request("POST /ota/erase?rate=1 HTTP/1.1\r\n\r\n").error == 404);
    CHECK(test_request("POST /ota/erase HTTP/1.1\r\nContent-Length: 1\r\n\r\n").error == 400);
    CHECK(SIV_OTA_INSTALL_IMAGE_MAX == CC35_OTA_SLOT_KB * 1024u + 8192u - 4096u + 20u);
    CHECK(SIV_OTA_IMAGE_MAX == SIV_OTA_INSTALL_IMAGE_MAX);
    CHECK(SIV_OTA_INSTALL_IMAGE_MAX > 6u * 1024u * 1024u && SIV_OTA_INSTALL_IMAGE_MAX <= 8u * 1024u * 1024u);
    char wire[160];
    snprintf(wire, sizeof(wire), "POST /ota/install HTTP/1.1\r\nContent-Length: %lu\r\n\r\n",
             (unsigned long)SIV_OTA_INSTALL_BODY_MAX);
    CHECK(test_request(wire).ready);
    snprintf(wire, sizeof(wire), "POST /ota/install HTTP/1.1\r\nContent-Length: %lu\r\n\r\n",
             (unsigned long)SIV_OTA_INSTALL_BODY_MAX + 1ul);
    CHECK(test_request(wire).error == 413);
    snprintf(wire, sizeof(wire), "POST /ota/verify HTTP/1.1\r\nContent-Length: %lu\r\n\r\n", (unsigned long)SIV_OTA_BODY_MAX);
    CHECK(test_request(wire).ready);
    snprintf(wire, sizeof(wire), "POST /ota/verify HTTP/1.1\r\nContent-Length: %lu\r\n\r\n",
             (unsigned long)SIV_OTA_BODY_MAX + 1ul);
    CHECK(test_request(wire).error == 413);
    CHECK(test_request("GET /status HTTP/1.1\r\n\r\n").route == ASSET_HTTP_STATUS);
    CHECK(test_request("POST /pack HTTP/1.1\r\nContent-Length: 4096\r\n\r\n").route == ASSET_HTTP_PACK);
    CHECK(test_request("POST /save HTTP/1.1\r\n\r\n").route == ASSET_HTTP_SAVE);
#endif
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    if (!strcmp(argv[1], "rate")) { test_pacing(); return 0; }
    if (!strcmp(argv[1], "http")) { test_http(); return 0; }
    backend = siv_soft_backend(&soft);
    CHECK(test_make(fixture, PLAIN, CHUNK, 1) == WIRE);
    soft_ops = backend.ops;
    siv_ops observed = *soft_ops;
    observed.cmac_update = test_update;
    backend.ops = &observed;
    backend.record = record;
    backend.record_size = sizeof(record);
    if (!strcmp(argv[1], "split")) { test_split(); }
    else if (!strcmp(argv[1], "install")) { install_mode = 1; test_split(); }
    else if (!strcmp(argv[1], "install_corrupt")) { install_mode = 1; test_corruption(); test_disconnect(); }
    else { CHECK(!strcmp(argv[1], "corrupt")); test_corruption(); }
    return 0;
}
