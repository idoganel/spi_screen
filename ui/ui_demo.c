#include "ui_demo.h"
#include "ui_fan.h"

static ui_demo_profile_t ui_demo_profile;

void ui_demo_set_profile(ui_demo_profile_t profile)
{
    ui_demo_profile = profile;
}

ui_demo_profile_t ui_demo_get_profile(void)
{
    return ui_demo_profile;
}

void ui_demo_step(uint32_t now_ms)
{
    /* An 8-second triangle, integrated analytically for reproducible rotation. */
    uint32_t t = now_ms % 8000U;
    uint32_t sample = ui_demo_profile == UI_DEMO_REALISTIC ? t / 1000U * 1000U : t;
    uint32_t ramp = sample <= 4000U ? sample : 8000U - sample;
    ui_fan_state_t state;
    state.speed_pct = (uint8_t)(ramp / 40U);
    state.temp_c_x10 = (int16_t)(220U + ramp * 430U / 4000U);
    state.heat_level = (uint8_t)(ramp / 1001U);
    state.mode = state.speed_pct == 0 ? 0 : (uint8_t)(1U + ramp / 1501U);
    ui_fan_set_state(&state);
    uint32_t continuous_ramp = t <= 4000U ? t : 8000U - t;
    uint64_t integral = t <= 4000U ? (uint64_t)t * t / 2U :
        16000000ULL - (uint64_t)continuous_ramp * continuous_ramp / 2U;
    if(ui_demo_profile == UI_DEMO_REALISTIC) {
        /* Integral of the held speed (0,25,50,75,100,75,50,25%).
         * Position is absolute, so skipped calls and time wrap cannot add drift. */
        static const uint16_t prefix[] = {0, 0, 25, 75, 150, 250, 325, 375};
        integral = (uint64_t)prefix[t / 1000U] * 1000U * 40U +
                   (uint64_t)ramp * (t % 1000U);
    }
    ui_fan_set_phase((uint16_t)((integral * 720U / 4000000U) % 360U));
}
