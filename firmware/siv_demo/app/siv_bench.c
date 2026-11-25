#include "siv_app.h"
#include "siv_hsm.h"
#include "siv_soft.h"

#include <FreeRTOS.h>
#include <task.h>
#include <string.h>

enum { SIV_BENCH_BYTES = 256 * 1024 };
typedef enum { SIV_BENCH_CMAC, SIV_BENCH_CTR, SIV_BENCH_SIV } siv_bench_mode;

static uint8_t siv_bench_dmem[SIV_WORK_CHUNK] __attribute__((section(".internalRAM.siv_work"), aligned(4)));
static uint8_t siv_bench_psram[SIV_WORK_CHUNK] __attribute__((section(".siv_psram"), aligned(32)));

static int siv_bench_run(const siv_backend *b, siv_bench_mode mode, const uint8_t *source, int external,
                         size_t chunk, uint8_t tag[SIV_BLOCK])
{
    const siv_ops *ops = b->ops;
    uint8_t counter[SIV_BLOCK] = {0};
    for (size_t total = 0; total < SIV_BENCH_BYTES; total += SIV_WORK_CHUNK) {
        siv_ctx ctx = {0};
        int rc;
        switch (mode) {
        case SIV_BENCH_CMAC: rc = ops->cmac_start(b->state, siv_demo_key); break;
        case SIV_BENCH_CTR: rc = ops->ctr_start(b->state, siv_demo_key + SIV_BLOCK, counter); break;
        default: rc = siv_decrypt_begin(&ctx, b, siv_demo_key, NULL, NULL, 0, tag, SIV_WORK_CHUNK); break;
        }
        for (size_t i = 0; !rc && i < SIV_WORK_CHUNK; i += chunk) {
            const uint8_t *in = source + i;
            if (external) {
                memcpy(siv_app_work, in, chunk);
                in = siv_app_work;
            }
            if (mode == SIV_BENCH_CMAC) {
                const size_t prefix = i + chunk == SIV_WORK_CHUNK ? chunk - SIV_BLOCK : chunk;
                rc = ops->cmac_update(b->state, in, prefix);
                if (!rc && prefix != chunk) {
                    rc = ops->cmac_final(b->state, in + prefix, SIV_BLOCK, tag);
                }
            } else if (mode == SIV_BENCH_CTR) {
                rc = ops->ctr_update(b->state, in, siv_app_output, chunk);
            } else {
                rc = siv_decrypt_update(&ctx, in, siv_app_output, chunk);
            }
        }
        if (!rc && mode == SIV_BENCH_CTR) {
            rc = ops->ctr_final(b->state);
        } else if (!rc && mode == SIV_BENCH_SIV) {
            size_t n;
            rc = siv_decrypt_final(&ctx, NULL, &n);
        }
        siv_abort(&ctx);
        ops->abort(b->state);
        if (rc) {
            return rc;
        }
    }
    return SIV_OK;
}

static int siv_bench_chunks(const siv_backend *b, const siv_backend *soft, uint32_t chunk)
{
    uint8_t header[SIV_HEADER_BYTES], file_id[SIV_BLOCK] = {0}, tag[SIV_BLOCK], position[8];
    uint32_t count = SIV_BENCH_BYTES / chunk;
    if (siv_container_header(header, SIV_BENCH_BYTES, chunk, (siv_version){1, 0, 0, 0}, file_id)) {
        return SIV_ERROR;
    }
    const uint8_t *ad[] = {header, position};
    const size_t lens[] = {sizeof(header), sizeof(position)};
    uint32_t us = 0;
    for (uint32_t i = 0; i < count; ++i) {
        siv_container_ad(position, i, count);
        if (siv_encrypt(soft, siv_demo_key, ad, lens, 2, siv_bench_dmem, siv_app_work, chunk, tag)) {
            return SIV_ERROR;
        }
        uint32_t begin = siv_app_time_us();
        if (siv_update_open(b, siv_demo_key, header, i, count, tag, siv_app_work, chunk)) {
            return SIV_ERROR;
        }
        us += siv_app_time_us() - begin;
        if (memcmp(siv_app_work, siv_bench_dmem, chunk)) {
            return SIV_ERROR;
        }
        siv_wipe(siv_app_work, chunk);
    }
    siv_app_print("SIV DATA backend=%s mode=siv2 src=dmem chunk=%lu chunks=%lu us_per_chunk=%lu\r\n",
                  b == soft ? "software" : "hsm", (unsigned long)chunk, (unsigned long)count,
                  (unsigned long)(us / count));
    return SIV_OK;
}

const char *siv_app_bench(void)
{
    static const size_t chunks[] = {256, 1024, 4096, 16384};
    static const char *const names[] = {"cmac", "ctr", "siv"};
    siv_soft state;
    siv_backend soft = siv_soft_backend(&state);
    const siv_backend *backends[] = {siv_hsm_backend(), &soft};
    if (siv_hsm_error()) {
        return siv_hsm_error();
    }
    for (size_t i = 0; i < sizeof(siv_bench_dmem); ++i) {
        siv_bench_dmem[i] = (uint8_t)(i ^ (i >> 7));
    }
    for (unsigned impl = 0; impl < 2; ++impl) {
        for (uint32_t chunk = 4096; chunk <= SIV_WORK_CHUNK; chunk *= 2) {
            if (siv_bench_chunks(backends[impl], &soft, chunk)) {
                return "bench_chunk_crypto";
            }
        }
    }
    for (unsigned mode = SIV_BENCH_CMAC; mode <= SIV_BENCH_SIV; ++mode) {
        uint8_t tag[SIV_BLOCK] = {0};
        if (mode == SIV_BENCH_SIV && siv_encrypt(&soft, siv_demo_key, NULL, NULL, 0, siv_bench_dmem,
                                                siv_bench_dmem, sizeof(siv_bench_dmem), tag)) {
            return "bench_prepare";
        }
        memcpy(siv_bench_psram, siv_bench_dmem, sizeof(siv_bench_psram));
        for (unsigned impl = 0; impl < 2; ++impl) {
            for (int ext = 0; ext <= 1; ++ext) {
                for (size_t i = 0; i < sizeof(chunks) / sizeof(chunks[0]); ++i) {
                    TickType_t begin = xTaskGetTickCount();
                    if (siv_bench_run(backends[impl], (siv_bench_mode)mode,
                                      ext ? siv_bench_psram : siv_bench_dmem, ext, chunks[i], tag)) {
                        return "bench_crypto";
                    }
                    unsigned long ms = (unsigned long)(xTaskGetTickCount() - begin) * portTICK_PERIOD_MS;
                    /* Both backends use polling in the sole runnable task.
                     * Elapsed ticks include interrupt time, and no idle wait. */
                    siv_app_print("SIV DATA backend=%s mode=%s src=%s chunk=%lu bytes=%u busy_ms=%lu KB/s=%lu\r\n",
                                  impl ? "software" : "hsm", names[mode], ext ? "psram" : "dmem",
                                  (unsigned long)chunks[i], (unsigned)SIV_BENCH_BYTES, ms,
                                  (unsigned long)SIV_BENCH_BYTES / (ms ? ms : 1));
                }
            }
        }
    }
    siv_wipe(siv_app_work, SIV_WORK_CHUNK);
    siv_wipe(siv_app_output, SIV_WORK_CHUNK);
    return NULL;
}
