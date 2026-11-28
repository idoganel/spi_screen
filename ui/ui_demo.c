#include "ui_demo.h"
#include "ui_fan.h"

static ui_demo_profile_t ui_demo_profile;
static uint32_t ui_demo_last_ms;
static uint32_t ui_demo_rotation;
/* Smoothed measured RPM with 4 fractional bits. The tach updates 4 times a second;
 * filtering at the frame rate keeps the icon from stepping with each update. */
static int32_t ui_demo_live_x16;

#define UI_DEMO_LIVE_TAU_MS 256U   /* the >> 8 in ui_demo_step */
/* The icon turns 720 degrees/s at 100%; the fan reaches about 4,900 RPM at 100%. */
#define UI_DEMO_LIVE_FULL_RPM 4900U

const char *ui_demo_name(void)
{
    return ui_demo_profile == UI_DEMO_OFF ? "off" :
           ui_demo_profile == UI_DEMO_SWEEP ? "sweep" :
           ui_demo_profile == UI_DEMO_LIVE ? "live" : "realistic";
}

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
    uint32_t elapsed = now_ms - ui_demo_last_ms;
    ui_demo_last_ms = now_ms;
    if(ui_demo_profile == UI_DEMO_OFF || ui_demo_profile == UI_DEMO_LIVE) {
        /* Rate in 1e-5 degrees per ms: 720 degrees/s at 100%. */
        uint32_t rate = ui_fan_control()->speed_pct * 720U;
        if(ui_demo_profile == UI_DEMO_LIVE) {
            /* First-order filter, factor elapsed/256 (a gap of 256 ms or more snaps). The
             * arithmetic shift rounds down, so a falling RPM reaches exactly 0 and the
             * icon really stops. */
            int32_t gap = (int32_t)ui_fan_live_rpm() * 16 - ui_demo_live_x16;
            ui_demo_live_x16 += (gap * (int32_t)(elapsed < UI_DEMO_LIVE_TAU_MS ? elapsed : UI_DEMO_LIVE_TAU_MS)) >> 8;
            /* x16 and 720 deg/s per 4,900 RPM: 720 / 16 = 45, 4,900 / 100 = 49. */
            rate = (uint32_t)ui_demo_live_x16 * 45U / (UI_DEMO_LIVE_FULL_RPM / 100U);
        }
        /* Carry fractional degrees; speed changes never reset the icon angle. */
        ui_demo_rotation = (uint32_t)((ui_demo_rotation + (uint64_t)elapsed * rate) % 36000000U);
        ui_fan_set_phase((uint16_t)(ui_demo_rotation / 100000U));
        return;
    }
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
    uint16_t angle = (uint16_t)((integral * 720U / 4000000U) % 360U);
    ui_demo_rotation = (uint32_t)angle * 100000U;
    ui_fan_set_phase(angle);
}
