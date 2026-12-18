#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "led_poc.h"
#include "spi0_guard.h"
#include "xflash_fake.h"

#define CHECK(c) do { if (!(c)) { fprintf(stderr, "line %d: %s\n", __LINE__, #c); exit(1); } } while (0)

static SPI_Config port;
static unsigned locked, opens, jobs, fail;
static uint32_t timer, pixels[6];
static char response[128];

void cc35_console_write(const char *text)
{
    CHECK(!locked);
    snprintf(response, sizeof(response), "%s", text);
}
uint32_t spi0_guard_take(void) { CHECK(!locked); locked = 1; return 0; }
void spi0_guard_give(void) { CHECK(locked); locked = 0; }
uint32_t ClockP_getSystemTickPeriod(void) { return 1000; }
uint32_t *xflash_fake_register(uint32_t address) { CHECK(address == SYSTIM_BASE); return &timer; }
void SPI_Params_init(SPI_Params *p) { memset(p, 0, sizeof(*p)); }
SPI_Handle SPI_open(unsigned index, const SPI_Params *p)
{
    CHECK(locked && index == CONFIG_SPI_XFLASH);
    CHECK(p->transferMode == SPI_MODE_BLOCKING && p->mode == SPI_CONTROLLER);
    CHECK(p->dataSize == 8 && p->frameFormat == SPI_POL0_PHA1);
    CHECK(p->bitRate == 6666667 && p->transferTimeout == 21);
    ++opens;
    return fail == 1 ? NULL : &port;
}
void SPI_close(SPI_Handle h) { CHECK(locked && h == &port && fail); }
bool SPI_transfer(SPI_Handle h, SPI_Transaction *t)
{
    CHECK(locked && h == &port && t->count == 656 && !t->rxBuf);
    const uint8_t *wire = t->txBuf;
    for (unsigned i = 0; i < 256; ++i) {
        CHECK(wire[i] == 0 && wire[400 + i] == 0);
    }
    for (unsigned i = 0; i < 6; ++i) {
        pixels[i] = 0;
        for (unsigned b = 0; b < 24; ++b) {
            uint8_t symbol = wire[256 + i * 24 + b];
            CHECK(symbol == 0xc0 || symbol == 0xf8);
            pixels[i] = (pixels[i] << 1) | (symbol == 0xf8 ? 1u : 0u);
        }
    }
    ++jobs;
    timer += 788;
    t->status = fail == 2 ? SPI_TRANSFER_FAILED : SPI_TRANSFER_COMPLETED;
    if (fail == 3) { --t->count; }
    return fail != 4;
}

int main(void)
{
    static const uint32_t grb[] = {0x002000, 0x200000, 0x000020, 0x202000, 0x200020, 0x002020};
    CHECK(!led_poc_command("LCD TEST", 0));
    led_poc_poll(99);
    CHECK(!opens && !jobs);
    timer = UINT32_MAX - 100;
    CHECK(led_poc_command("LED TEST", 0));
    CHECK(!memcmp(pixels, grb, sizeof(grb)) && !strcmp(response, "LED OK\r\n"));
    CHECK(led_poc_command("LED RUN", UINT32_MAX - 10));
    CHECK(pixels[0] == 0x200020 && pixels[1] == 0);
    led_poc_poll(21);
    CHECK(jobs == 2);
    led_poc_poll(22);
    CHECK(jobs == 3 && pixels[0] == 0x1c001c && pixels[1] == 0x040004);
    led_poc_poll(9000);
    CHECK(jobs == 4 && opens == 1);
    CHECK(led_poc_command("LED OFF", 9001));
    for (unsigned i = 0; i < 6; ++i) { CHECK(pixels[i] == 0); }
    led_poc_poll(9999);
    CHECK(jobs == 5);
    fail = 2;
    CHECK(led_poc_command("LED RUN", 0));
    CHECK(!strcmp(response, "LED ERROR SPI0\r\n"));
    led_poc_poll(100);
    CHECK(jobs == 6 && !locked);
    fail = 1;
    CHECK(led_poc_command("LED TEST", 0) && !locked && jobs == 6);
    fail = 3;
    CHECK(led_poc_command("LED OFF", 0) && !locked);
    fail = 4;
    CHECK(led_poc_command("LED TEST", 0) && !locked);
    fail = 0;
    CHECK(led_poc_command("LED RUN", 0));
    fail = 2;
    led_poc_poll(33);
    CHECK(led_poc_command("LED STATUS", 34));
    CHECK(!strcmp(response, "LED running=0 frames=6 errors=5 max_transfer_us=788\r\n"));
    return 0;
}
