#include "led_fx.h"

#define LED_FAN_EASE_MS 500u
#define LED_FAN_BREATH_MS 4000u
#define LED_FAN_CYCLE 1000000u /* millihertz times milliseconds */

/* All blend weights are thousandths. Flatten both ends of each half-wave
 * so the glow turns around smoothly without a sine table. */
static unsigned led_fan_smooth(unsigned x)
{
    return x * x * (3000u - 2u * x) / 1000000u;
}

static unsigned led_fan_mix(unsigned a, unsigned b, unsigned weight)
{
    return (a * (1000u - weight) + b * weight + 500u) / 1000u;
}

static unsigned led_fan_pulse(unsigned phase)
{
    return led_fan_smooth(phase < 1000u ? phase : 2000u - phase);
}

static unsigned led_fan_rate(unsigned heat)
{
    /* Tenths of a percent to millihertz, anchored at 1% and 100%. */
    return heat <= 10u ? 300u : 300u + (heat - 10u) * 1700u / 990u;
}

void led_fx_fan(const led_fx_inputs_t *in, uint32_t now_ms, uint32_t *rgb)
{
    /* The LED task is the sole renderer. Keep wave strength independent
     * of heat so even a 0 <-> 1% change gets the full crossfade. */
    static bool started;
    static uint32_t last_ms, phase, breath;
    static unsigned heat, wave, from_heat, from_wave, target, age, intro;
    unsigned duty = in->duty_pct > 100u ? 100u : in->duty_pct;
    unsigned goal = duty * 10u;
    if (!started) {
        started = true;
        last_ms = now_ms;
        breath = (now_ms - in->start_ms) % LED_FAN_BREATH_MS;
        heat = target = goal;
        wave = duty ? 1000u : 0u;
        age = LED_FAN_EASE_MS;
        intro = duty ? LED_FAN_EASE_MS : 0u;
    }

    uint32_t dt = now_ms - last_ms;
    last_ms = now_ms;
    unsigned ramp = LED_FAN_EASE_MS - age;
    if (ramp > dt) { ramp = dt; }
    /* Integrate speed instead of multiplying absolute time by a changing
     * rate. Split off any steady interval and bound long gaps behind OTA. */
    if (ramp) {
        unsigned old_rate = led_fan_rate(heat);
        age += ramp;
        unsigned blend = led_fan_smooth(age * 1000u / LED_FAN_EASE_MS);
        heat = led_fan_mix(from_heat, target, blend);
        wave = led_fan_mix(from_wave, target ? 1000u : 0u, blend);
        phase += ramp * (old_rate + led_fan_rate(heat)) / 2u;
    }
    phase += ((dt - ramp) % LED_FAN_CYCLE) * led_fan_rate(heat);
    phase %= LED_FAN_CYCLE;
    breath = (breath + dt % LED_FAN_BREATH_MS) % LED_FAN_BREATH_MS;
    if (goal != target) {
        from_heat = heat;
        from_wave = wave;
        target = goal;
        age = 0;
    }

    /* Start the first idle breath at DIN and fade in its neighbours. */
    intro += dt < LED_FAN_EASE_MS - intro ? dt : LED_FAN_EASE_MS - intro;
    unsigned fade = led_fan_smooth(intro * 1000u / LED_FAN_EASE_MS);
    unsigned idle = led_fan_mix(128u, 255u, led_fan_pulse(breath * 2000u / LED_FAN_BREATH_MS));
    if (!wave && !heat && intro == LED_FAN_EASE_MS) {
        for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) { rgb[i] = idle * 0x101u; }
        return;
    }

    unsigned red = heat <= 10u ? 0u : heat < 500u ? (heat - 10u) * 255u / 490u : 255u;
    unsigned warm = heat > 500u ? (heat - 500u) * 2u : 0u;
    unsigned green = led_fan_mix(255u, 96u, warm);
    unsigned blue = led_fan_mix(255u, 0u, warm);
    for (unsigned i = 0; i < LED_STRIP_COUNT; ++i) {
        unsigned offset = i * LED_FAN_CYCLE / LED_STRIP_COUNT;
        unsigned pos = (phase + LED_FAN_CYCLE - offset) % LED_FAN_CYCLE;
        unsigned moving = led_fan_mix(144u, 255u, led_fan_pulse(pos * 2000u / LED_FAN_CYCLE));
        unsigned level = led_fan_mix(idle, moving, wave);
        if (i && intro < LED_FAN_EASE_MS) { level = led_fan_mix(0u, level, fade); }
        rgb[i] = ((red * level / 255u) << 16) | ((green * level / 255u) << 8) | (blue * level / 255u);
    }
}
