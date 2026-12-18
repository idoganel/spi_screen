#define ASSET_PLAYER_AMBIENT_TEST 1
#include "../../platform/cc35xx/asset_player.c"

/* Reuse the LED task fakes and real setter with an independent test entry. */
#define main led_strip_test_main
#include "test_led_strip.c"
#undef main

static uint8_t band_data[ASSET_BAND_BYTES];
static int lcd_error;

int st7789_set_window(uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
    CHECK(x == 0 && y % 34 == 0 && w == 240 && h == (y == 238 ? 2 : 34));
    return 0;
}

int st7789_write_async(const void *data, size_t n, st7789_order_t order)
{
    CHECK(data == band_data && n <= sizeof(band_data) / 2);
    CHECK(order == (CC35_VIDEO_XFER == 1 ? ST7789_ORDER_NATIVE : ST7789_ORDER_WIRE));
    return lcd_error;
}

static void put_pixel(unsigned x, unsigned y, uint16_t color)
{
    uint8_t *p = band_data + 2 * (240 * y + x);
    p[CC35_VIDEO_XFER == 1 ? 1 : 0] = (uint8_t)(color >> 8);
    p[CC35_VIDEO_XFER == 1 ? 0 : 1] = (uint8_t)color;
}

static uint32_t output[LED_STRIP_COUNT];

static led_fx_t render(uint32_t now, unsigned brightness)
{
    return led_fx_render(&led_strip_inputs, now, LED_STRIP_AUTO, brightness, output);
}

static void test_bands(void)
{
    const uint16_t columns[] = {0xf800, 0x07e0, 0x001f, 0xffe0, 0x07ff, 0xf81f};
    const uint32_t expected[] = {0xff0000, 0x00ff00, 0x0000ff, 0xffff00, 0x00ffff, 0xff00ff};
    uint32_t colors[LED_STRIP_COUNT] = {0};
    for (unsigned y = 0; y < 34; ++y) {
        for (unsigned x = 0; x < 240; ++x) { put_pixel(x, y, columns[x / 40]); }
    }
    CHECK(!asset_player_send(colors, 0, band_data, sizeof(band_data)));
    CHECK(!memcmp(colors, expected, sizeof(expected)));
    ticks = 10;
    led_strip_ambient(colors);
    CHECK(render(ticks, 100) == LED_FX_AMBIENT);
    CHECK(!memcmp(output, expected, sizeof(expected)));
    CHECK(render(ticks, 25) == LED_FX_AMBIENT && output[4] == 0x003f3f);

    /* A skipped top may be followed by lower bands or by no sends at all.
     * Reuse of the scratch buffer must never change the cached colours. */
    memset(band_data, 0, sizeof(band_data));
    for (unsigned frame = 1; frame <= 20; ++frame) {
        if (frame == 1) { CHECK(!asset_player_send(colors, 1, band_data, sizeof(band_data))); }
        if (frame == 2) { CHECK(!asset_player_send(colors, 7, band_data, 960)); }
        ticks += 33;
        led_strip_ambient(colors);
        CHECK(render(ticks, 100) == LED_FX_AMBIENT);
        CHECK(!memcmp(output, expected, sizeof(expected)));
    }
    lcd_error = 1;
    CHECK(asset_player_send(colors, 0, band_data, sizeof(band_data)));
    lcd_error = 0;
    CHECK(!asset_player_send(NULL, 0, band_data, sizeof(band_data)));
    CHECK(!memcmp(colors, expected, sizeof(expected)));
    CHECK(render(ticks + 249, 100) == LED_FX_AMBIENT);
    CHECK(render(ticks + 250, 100) == LED_FX_FAN);

    /* One fifth red horizontally, two fifths green vertically, white
     * elsewhere. Check channel averaging, including the 6-bit green. */
    for (unsigned y = 0; y < 34; ++y) {
        for (unsigned x = 0; x < 240; ++x) {
            uint16_t pixel = (uint16_t)(x < 40 ? (x < 8 ? 0xf800 : 0) :
                x < 80 ? (y >= 21 ? 0x07e0 : 0) : x < 120 ? 0x8410 : 0xffff);
            put_pixel(x, y, pixel);
        }
    }
    CHECK(!asset_player_send(colors, 0, band_data, sizeof(band_data)));
    CHECK(colors[0] == 0x330000 && colors[1] == 0x006600 && colors[2] == 0x848284);
    CHECK(colors[3] == 0xffffff && colors[5] == 0xffffff);
}

static void test_fades(void)
{
    uint32_t colors[] = {0xff000000, 0x080c08, 0x0f0000, 0x101010, 0x806040, 0xffffff};
    ticks = UINT32_MAX - 100;
    led_strip_ambient(colors);
    CHECK(render(ticks, 100) == LED_FX_AMBIENT);
    CHECK(!output[0] && !output[1] && !output[2]);
    CHECK(output[3] == 0x101010 && output[4] == 0x84603c && output[5] == 0xffffff);
    ticks += 33;
    colors[0] = 0x0000ff;
    colors[5] = 0;
    led_strip_ambient(colors);
    CHECK(render(ticks, 100) == LED_FX_AMBIENT && !output[0] && output[5] == 0xffffff);
    ticks += 33;
    led_strip_ambient(colors);
    CHECK(render(ticks, 100) == LED_FX_AMBIENT && output[0] == 84 && output[5] == 0xababab);
    CHECK(render(ticks + 17, 100) == LED_FX_AMBIENT && output[0] == 128);
    CHECK(render(ticks + 17, 25) == LED_FX_AMBIENT && output[0] == 32);
    CHECK(render(ticks + 66, 100) == LED_FX_AMBIENT && output[0] == 252);
    CHECK(render(ticks + 67, 100) == LED_FX_AMBIENT && output[0] == 255 && !output[5]);
    CHECK(output[4] == 0x84603c);

    ticks += 67;
    memset(colors, 0, sizeof(colors));
    led_strip_ambient(colors);
    ticks += 50;
    colors[0] = 0xff0000;
    led_strip_ambient(colors);
    CHECK(render(ticks, 100) == LED_FX_AMBIENT && output[0] == 0x000080);
    CHECK(render(ticks + 50, 100) == LED_FX_AMBIENT && output[0] == 0x800040);
    CHECK(render(ticks + 100, 100) == LED_FX_AMBIENT && output[0] == 0xff0000);
    ticks += 250;
    memset(colors, 0, sizeof(colors));
    led_strip_ambient(colors);
    CHECK(render(ticks, 100) == LED_FX_AMBIENT);
    CHECK(!memcmp(output, colors, sizeof(colors)));
}

int main(void)
{
    test_bands();
    test_fades();
    return 0;
}
