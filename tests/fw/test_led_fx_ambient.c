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

/* Paint the 16 edge patches independently of the player's sample grid.
 * Clockwise from red at the top, with black gaps between patches. */
static uint16_t edge_pixel(unsigned x, unsigned y)
{
    if (y < 20 || y >= 220) {
        if (x < 20) { return y < 20 ? 0x4208 : 0xf81f; }
        if (x >= 220) { return y < 20 ? 0xffe0 : 0x07ff; }
        if (x >= 54 && x < 86) { return y < 20 ? 0x2104 : 0x801f; }
        if (x >= 104 && x < 136) { return y < 20 ? 0xf800 : 0x001f; }
        if (x >= 154 && x < 186) { return y < 20 ? 0xfc00 : 0x041f; }
    }
    if (x < 20 || x >= 220) {
        if (y >= 54 && y < 86) { return x < 20 ? 0x8410 : 0x87e0; }
        if (y >= 104 && y < 136) { return x < 20 ? 0xffff : 0x07e0; }
        if (y >= 154 && y < 186) { return x < 20 ? 0xf810 : 0x07f0; }
    }
    return 0;
}

static void test_bands(void)
{
    static const uint32_t expected[LED_STRIP_COUNT] = {
        0xff0000, 0xff8200, 0xffff00, 0x84ff00, 0x00ff00, 0x00ff84, 0x00ffff, 0x0082ff,
        0x0000ff, 0x8400ff, 0xff00ff, 0xff0084, 0xffffff, 0x848284, 0x424142, 0x212021
    };
    asset_player_ambient_t ambient = {0};
    for (unsigned band = 0; band < 8; ++band) {
        unsigned rows = band == 7 ? 2u : ASSET_BAND_ROWS;
        for (unsigned y = 0; y < rows; ++y) {
            for (unsigned x = 0; x < 240; ++x) {
                put_pixel(x, y, edge_pixel(x, band * ASSET_BAND_ROWS + y));
            }
        }
        CHECK(!asset_player_send(&ambient, band, band_data, rows * 480u));
    }
    CHECK(!memcmp(ambient.colors, expected, sizeof(expected)));
    ticks = 10;
    asset_player_publish_ambient(&ambient);
    CHECK(render(ticks, 100) == LED_FX_AMBIENT);
    CHECK(!memcmp(output, expected, sizeof(expected)));
    CHECK(render(ticks, 25) == LED_FX_AMBIENT && output[6] == 0x003f3f);

    /* An all-SKIP frame still renews the ambient window. */
    memset(band_data, 0, sizeof(band_data));
    for (unsigned frame = 1; frame <= 20; ++frame) {
        if (frame == 1) { CHECK(!asset_player_send(&ambient, 7, band_data, 960)); }
        ticks += 33;
        asset_player_publish_ambient(&ambient);
        CHECK(render(ticks, 100) == LED_FX_AMBIENT);
        CHECK(!memcmp(output, expected, sizeof(expected)));
    }
    lcd_error = 1;
    CHECK(asset_player_send(&ambient, 0, band_data, sizeof(band_data)));
    lcd_error = 0;
    CHECK(!asset_player_send(NULL, 0, band_data, sizeof(band_data)));
    asset_player_publish_ambient(NULL);
    CHECK(led_strip_inputs.ambient_ms == ticks);
    CHECK(!memcmp(ambient.colors, expected, sizeof(expected)));
    CHECK(render(ticks + 249, 100) == LED_FX_AMBIENT);
    CHECK(render(ticks + 250, 100) == LED_FX_FAN);

    /* Blacken just the lower halves of the upper side patches. Repeating
     * the update must preserve the skipped upper halves without drift. */
    for (unsigned repeat = 0; repeat < 3; ++repeat) {
        CHECK(!asset_player_send(&ambient, 2, band_data, sizeof(band_data)));
        CHECK(ambient.colors[3] == 0x428000 && ambient.colors[13] == 0x424142);
        for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) {
            if (i != 3 && i != 13) { CHECK(ambient.colors[i] == expected[i]); }
        }
    }
    CHECK(!asset_player_send(&ambient, 1, band_data, sizeof(band_data)));
    CHECK(!ambient.colors[3] && !ambient.colors[13]);
    CHECK(!asset_player_send(&ambient, 4, band_data, sizeof(band_data)));
    CHECK(ambient.colors[5] == 0x008042 && ambient.colors[11] == 0x800042);
    CHECK(!asset_player_send(&ambient, 5, band_data, sizeof(band_data)));
    CHECK(!ambient.colors[5] && !ambient.colors[11]);

    /* Half red horizontally, one quarter green vertically. */
    for (unsigned y = 0; y < 34; ++y) {
        for (unsigned x = 0; x < 240; ++x) {
            uint16_t pixel = (uint16_t)((x < 120 ? 0xf800 : 0) | (y < 5 ? 0x07e0 : 0));
            put_pixel(x, y, pixel);
        }
    }
    CHECK(!asset_player_send(&ambient, 0, band_data, sizeof(band_data)));
    CHECK(ambient.colors[0] == 0x804000 && ambient.colors[1] == 0x004000);
    CHECK(ambient.colors[15] == 0xff4000 && ambient.colors[8] == expected[8]);
}

static void test_fades(void)
{
    uint32_t colors[LED_STRIP_COUNT] = {0xff000000, 0x080c08, 0x0f0000, 0x101010, 0x806040, 0xffffff};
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
