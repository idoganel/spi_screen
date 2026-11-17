#include "ui_demo.h"
#include "ui_fan.h"

void ui_demo_step(uint32_t now_ms)
{
    /* An 8-second triangle, integrated analytically for reproducible rotation. */
    uint32_t t = now_ms % 8000U;
    uint32_t ramp = t <= 4000U ? t : 8000U - t;
    ui_fan_state_t state;
    state.speed_pct = (uint8_t)(ramp / 40U);
    state.temp_c_x10 = (int16_t)(220U + ramp * 430U / 4000U);
    state.heat_level = (uint8_t)(ramp / 1001U);
    state.mode = state.speed_pct == 0 ? 0 : (uint8_t)(1U + ramp / 1501U);
    ui_fan_set_state(&state);
    uint64_t integral = t <= 4000U ? (uint64_t)t * t / 2U :
        16000000ULL - (uint64_t)ramp * ramp / 2U;
    ui_fan_set_phase((uint16_t)((integral * 720U / 4000000U) % 360U));
}
