#include "input_lvgl.h"
#include "lvgl.h"
#include "ui_fan.h"
#include "ui_demo.h"
#include "ui_app.h"
#include <stdio.h>
#include <string.h>

static lv_indev_t *input_lvgl_encoder;

static void input_lvgl_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    input_event_t event;
    /* The fan owns the direct-edit/click-next policy. Keep LVGL's implicit
     * navigate/edit toggle out of this one-knob interface. */
    while(input_read(&event)) ui_fan_input(event.steps, event.click);
#if CC35_INPUT_BTN_EVENTS
    /* Typed NAV/FUNC presses go to the demo state machine. This read callback runs in the LVGL
     * task, the single consumer of the typed queue. ui_app_event ignores events until ui_app_init. */
    input_btn_event_t button;
    while(input_btn_pop(&button)) {
        ui_btn_event_t app_event = { button.button, button.kind };
        ui_app_event(app_event, lv_tick_get());
    }
#endif
    data->state = LV_INDEV_STATE_RELEASED;
    data->enc_diff = 0;
}

int input_lvgl_start(void)
{
    if(input_start() != 0) return -1;
    input_lvgl_encoder = lv_indev_create();
    if(!input_lvgl_encoder) return -1;
    lv_indev_set_type(input_lvgl_encoder, LV_INDEV_TYPE_ENCODER);
    lv_indev_set_read_cb(input_lvgl_encoder, input_lvgl_read);
    lv_indev_set_group(input_lvgl_encoder, ui_fan_group());
    return 0;
}

void input_lvgl_execute(input_event_t event, bool query, char *out, size_t capacity)
{
    if(!query && !input_inject(event)) {
        snprintf(out, capacity, "ERROR input queue full/unavailable\r\n");
        return;
    }
    /* Drain before reporting so the command's state includes its own event. */
    lv_indev_read(input_lvgl_encoder);
    input_report(out, capacity);
    const ui_ctrl_t *ctrl = ui_fan_control();
    size_t used = strlen(out);
    snprintf(out + used, capacity - used,
        "STATE speed=%u mode=%u heat=%u focus=%s demo=%s\r\n",
        ctrl->speed_pct, ctrl->mode, ctrl->heat_level,
        ctrl->focus == UI_CTRL_SPEED ? "speed" : ctrl->focus == UI_CTRL_MODE ? "mode" : "heat",
        ui_demo_name());
}
