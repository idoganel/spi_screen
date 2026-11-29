#include "flash_stress_core.h"
#include <stdio.h>
#include <string.h>

void flash_stress_hist_add(flash_stress_hist_t *hist, uint32_t us)
{
    static const uint32_t edges[] = {1000, 5000, 20000, 50000, 100000, 200000};
    unsigned bin = 0;
    while (bin < 6 && us >= edges[bin]) { ++bin; }
    ++hist->bins[bin]; ++hist->count; hist->total += us;
    if (us > hist->maximum) { hist->maximum = us; }
}

uint32_t flash_stress_erase_percentile(const flash_stress_core_t *s, uint32_t percent)
{
    if (!s->erase.count) { return 0; }
    /* At most 10,000 x 320 calls per run. Return the nearest-rank bucket
     * ceiling, capped by the observed maximum (also the overflow bound). */
    uint32_t rank = (s->erase.count * percent + 99U) / 100U;
    uint32_t count = 0;
    for (uint32_t i = 0; i < FLASH_STRESS_ERASE_BUCKETS - 1; ++i) {
        count += s->erase_ms_bins[i];
        if (count >= rank) {
            uint32_t upper = (i + 1U) * 1000U - 1U;
            return upper < s->erase.maximum ? upper : s->erase.maximum;
        }
    }
    return s->erase.maximum;
}

uint8_t flash_stress_pattern(uint32_t pass, uint32_t sector, uint32_t offset)
{
    /* Bijective word mixing makes changing any one coordinate change the word.
     * Zero magic keeps even a completed stress sector unrecognizable as P2. */
    if (!sector && offset < 4) { return 0; }
    uint32_t word = pass * 0x9e3779b9U ^ sector * 0x85ebca6bU ^ (offset / 4) * 0xc2b2ae35U;
    word ^= word >> 16; word *= 0x7feb352dU; word ^= word >> 15;
    word *= 0x846ca68bU; word ^= word >> 16;
    return (uint8_t)(word >> ((offset % 4) * 8));
}

void flash_stress_sample_time(flash_stress_core_t *s, const flash_stress_io_t *io)
{
    uint32_t now = io->us(io->context);
    s->elapsed_us += (uint32_t)(now - s->previous_us); s->previous_us = now;
}

static uint32_t flash_stress_crc(const uint8_t *data)
{
    uint32_t crc = 0xffffffffU;
    for (unsigned i = 0; i < FLASH_STRESS_SECTOR; ++i) {
        crc ^= data[i];
        for (unsigned b = 0; b < 8; ++b) { crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1U))); }
    }
    return ~crc;
}

static int flash_stress_call(flash_stress_core_t *s, const flash_stress_io_t *io,
                             unsigned kind, uint32_t offset, uint8_t *buffer, size_t size)
{
    const uint32_t region = FLASH_STRESS_SECTORS * FLASH_STRESS_SECTOR;
    if (offset > region || size > region - offset) { ++s->xmem_errors; s->running = 0; return 0; }
    uint32_t start = io->us(io->context);
    int failed = kind == 0 ? io->read(io->context, offset, buffer, size) :
                 kind == 1 ? io->erase(io->context, offset, size) : io->write(io->context, offset, buffer, size);
    uint32_t elapsed = io->us(io->context) - start;
    flash_stress_hist_add(kind == 0 ? &s->read : kind == 1 ? &s->erase : &s->write, elapsed);
    if (kind == 1) {
        uint32_t ms = elapsed / 1000U;
        ++s->erase_ms_bins[ms < FLASH_STRESS_ERASE_BUCKETS ? ms : FLASH_STRESS_ERASE_BUCKETS - 1];
    }
    flash_stress_sample_time(s, io);
    if (failed) { ++s->xmem_errors; s->running = 0; return 0; }
    if (kind != 1) { s->bytes += size; }
    return 1;
}

const char *flash_stress_begin(flash_stress_core_t *s, const flash_stress_config_t *c,
                             const flash_stress_io_t *io, uint8_t *buffer, int pending)
{
    if (s->running) { return "running"; }
    if (pending) { return "handoff_pending"; }
    if (!c->passes || c->passes > 10000 || !c->sectors || c->sectors > FLASH_STRESS_SECTORS || c->read_only > 1 ||
        (c->chunk != 256 && c->chunk != 1024 && c->chunk != 4096)) { return "parameters"; }
    memset(s, 0, sizeof(*s)); s->config = *c; s->running = 1;
    s->previous_us = io->us(io->context);
    /* Untested sectors are protected by pre-test CRCs, checked after every pass.
     * READ also establishes a baseline so later passes detect content changes. */
    for (uint32_t i = c->read_only ? 0 : c->sectors; i < FLASH_STRESS_SECTORS; ++i) {
        if (!flash_stress_call(s, io, 0, i * FLASH_STRESS_SECTOR, buffer, FLASH_STRESS_SECTOR)) { return "read"; }
        s->baseline[i] = flash_stress_crc(buffer);
    }
    if (!c->read_only) {
        memset(buffer, 0, 4);
        if (!flash_stress_call(s, io, 2, 0, buffer, 4)) { return "invalidate"; }
        if (!flash_stress_call(s, io, 0, 0, buffer, 4)) { return "invalidate_read"; }
        if (buffer[0] || buffer[1] || buffer[2] || buffer[3]) {
            ++s->verify_errors; s->running = 0; return "invalidate_verify";
        }
        s->invalidated = 1;
    }
    return NULL;
}

static void flash_stress_verify(flash_stress_core_t *s, const uint8_t *buffer, uint32_t sector, int erased)
{
    for (uint32_t i = 0; i < FLASH_STRESS_SECTOR; ++i) {
        uint8_t expected = erased ? 255 : flash_stress_pattern(s->pass, sector, i);
        if (buffer[i] != expected) { ++s->verify_errors; }
    }
}

void flash_stress_step(flash_stress_core_t *s, const flash_stress_io_t *io, uint8_t *buffer, int stop)
{
    if (!s->running) { return; }
    if (stop) { s->stopped = 1; s->running = 0; flash_stress_sample_time(s, io); return; }
    uint32_t sector = s->sector, offset = sector * FLASH_STRESS_SECTOR;
    if (!s->config.read_only) {
        if (!flash_stress_call(s, io, 1, offset, buffer, FLASH_STRESS_SECTOR) ||
            !flash_stress_call(s, io, 0, offset, buffer, FLASH_STRESS_SECTOR)) { return; }
        flash_stress_verify(s, buffer, sector, 1);
        for (uint32_t i = 0; i < FLASH_STRESS_SECTOR; ++i) { buffer[i] = flash_stress_pattern(s->pass, sector, i); }
        for (uint32_t i = 0; i < FLASH_STRESS_SECTOR; i += s->config.chunk) {
            if (!flash_stress_call(s, io, 2, offset + i, buffer + i, s->config.chunk)) { return; }
        }
    }
    if (!flash_stress_call(s, io, 0, offset, buffer, FLASH_STRESS_SECTOR)) { return; }
    if (s->config.read_only) {
        uint32_t crc = flash_stress_crc(buffer); s->crc32 = crc;
        if (crc != s->baseline[sector]) { ++s->verify_errors; }
    } else { flash_stress_verify(s, buffer, sector, 0); }
    ++s->completed;
    if (++s->sector == s->config.sectors) {
        for (uint32_t i = 0; i < FLASH_STRESS_SECTORS; ++i) {
            if (!flash_stress_call(s, io, 0, i * FLASH_STRESS_SECTOR, buffer, FLASH_STRESS_SECTOR)) { return; }
            uint32_t crc = flash_stress_crc(buffer); s->crc32 = crc;
            if (!s->config.read_only && i < s->config.sectors) { flash_stress_verify(s, buffer, i, 0); }
            else if (crc != s->baseline[i]) { ++s->verify_errors; }
        }
        s->sector = 0;
        if (++s->pass == s->config.passes) { s->running = 0; }
    }
    flash_stress_sample_time(s, io);
}

int flash_stress_format(char *out, size_t size, const char *label, const flash_stress_core_t *s)
{
    int n = snprintf(out, size,
        "FLASH STRESS %s mode=%s passes=%lu sectors=%lu pass=%lu sector=%lu completed=%lu bytes=%llu "
        "verify_errors=%lu xmem_errors=%lu erase_count=%lu erase_avg_us=%llu erase_max_us=%lu "
        "erase_p50_us=%lu erase_p99_us=%lu "
        "write_count=%lu write_avg_us=%llu write_max_us=%lu read_count=%lu read_avg_us=%llu read_max_us=%lu "
        "chunk=%lu gap_ms=%lu elapsed_ms=%llu running=%lu stopped=%lu invalidated=%lu crc32=%08lx",
        label, s->config.read_only ? "read" : "rw", (unsigned long)s->config.passes, (unsigned long)s->config.sectors,
        (unsigned long)s->pass, (unsigned long)s->sector, (unsigned long)s->completed, (unsigned long long)s->bytes,
        (unsigned long)s->verify_errors, (unsigned long)s->xmem_errors, (unsigned long)s->erase.count,
        (unsigned long long)(s->erase.count ? s->erase.total / s->erase.count : 0), (unsigned long)s->erase.maximum,
        (unsigned long)flash_stress_erase_percentile(s, 50), (unsigned long)flash_stress_erase_percentile(s, 99),
        (unsigned long)s->write.count, (unsigned long long)(s->write.count ? s->write.total / s->write.count : 0),
        (unsigned long)s->write.maximum, (unsigned long)s->read.count,
        (unsigned long long)(s->read.count ? s->read.total / s->read.count : 0), (unsigned long)s->read.maximum,
        (unsigned long)s->config.chunk, (unsigned long)s->config.gap_ms, (unsigned long long)(s->elapsed_us / 1000),
        (unsigned long)s->running, (unsigned long)s->stopped, (unsigned long)s->invalidated, (unsigned long)s->crc32);
    return n > 0 && (size_t)n < size ? n : 0;
}
