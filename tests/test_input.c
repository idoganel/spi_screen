#include "input_core.h"
#include "ui_ctrl.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while(0)

int main(void)
{
    ui_ctrl_t ctrl = {0};
    ui_ctrl_set(&ctrl, -1, 9, -3);
    CHECK(ctrl.speed_pct == 0 && ctrl.mode == 3 && ctrl.heat_level == 0);
    ui_ctrl_turn(&ctrl, INT32_MAX); CHECK(ctrl.speed_pct == 100);
    ui_ctrl_turn(&ctrl, INT32_MIN); CHECK(ctrl.speed_pct == 0);
    ui_ctrl_click(&ctrl); CHECK(ctrl.focus == UI_CTRL_MODE);
    ui_ctrl_turn(&ctrl, 1); CHECK(ctrl.mode == 0);
    ui_ctrl_turn(&ctrl, -1); CHECK(ctrl.mode == 3);
    ui_ctrl_turn(&ctrl, INT32_MIN); CHECK(ctrl.mode == 3);
    ui_ctrl_click(&ctrl); CHECK(ctrl.focus == UI_CTRL_HEAT);
    ui_ctrl_turn(&ctrl, 100); CHECK(ctrl.heat_level == 3);
    ui_ctrl_turn(&ctrl, -100); CHECK(ctrl.heat_level == 0);
    ui_ctrl_click(&ctrl); CHECK(ctrl.focus == UI_CTRL_SPEED);

    input_queue_t queue = {0};
    input_event_t event;
    CHECK(!input_queue_pop(&queue, &event));
    /* Exercise wrap at UINT_MAX as well as repeated array-index wrapping. */
    atomic_store(&queue.head, UINT_MAX - 4U);
    atomic_store(&queue.tail, UINT_MAX - 4U);
    for(unsigned pass = 0; pass < 100; ++pass) {
        for(unsigned i = 0; i < INPUT_QUEUE_SIZE; ++i)
            CHECK(input_queue_push(&queue, (input_event_t){(int16_t)i, (i & 1U) != 0}));
        CHECK(!input_queue_push(&queue, (input_event_t){99, true}));
        for(unsigned i = 0; i < INPUT_QUEUE_SIZE; ++i) {
            CHECK(input_queue_pop(&queue, &event));
            CHECK(event.steps == (int16_t)i && event.click == ((i & 1U) != 0));
        }
        CHECK(!input_queue_pop(&queue, &event));
    }
    CHECK(atomic_load(&queue.dropped) == 100);

    input_button_t button = {0};
    CHECK(!input_button_update(&button, true, 10, 1).steps);
    CHECK(!input_button_update(&button, false, 20, 1).steps);
    CHECK(!input_button_update(&button, true, 30, 1).steps);
    CHECK(!input_button_update(&button, true, 54, 1).steps && !button.stable);
    CHECK(!input_button_update(&button, true, 55, 1).steps && button.stable);
    CHECK(!input_button_update(&button, false, 100, 1).steps);
    CHECK(input_button_update(&button, false, 125, 1).steps == 1);
    CHECK(!input_button_update(&button, false, 150, 1).steps);
    button = (input_button_t){0};
    uint32_t origin = UINT32_MAX - 100U;
    input_button_update(&button, true, origin, -1);
    input_button_update(&button, true, origin + 25U, -1);
    CHECK(!input_button_update(&button, true, origin + 624U, -1).click);
    CHECK(input_button_update(&button, true, origin + 625U, -1).click);
    CHECK(!input_button_update(&button, true, origin + 2000U, -1).click);
    input_button_update(&button, false, origin + 2001U, -1);
    event = input_button_update(&button, false, origin + 2026U, -1);
    CHECK(!event.steps && !event.click);
    input_button_update(&button, true, 3000U, -1);
    input_button_update(&button, true, 3025U, -1);
    input_button_update(&button, false, 3050U, -1);
    CHECK(input_button_update(&button, false, 3075U, -1).steps == -1);

    uint32_t previous = 65534;
    int32_t residue = 0;
    CHECK(input_encoder_steps(&previous, &residue, 2, 16) == 1);
    CHECK(input_encoder_steps(&previous, &residue, 65534, 16) == -1);
    CHECK(input_encoder_steps(&previous, &residue, 65535, 16) == 0 && residue == 1);
    CHECK(input_encoder_steps(&previous, &residue, 2, 16) == 1 && residue == 0);
    bool query;
    CHECK(input_parse(" input ", &event, &query) == 1 && query);
    CHECK(input_parse("INPUT +1000", &event, &query) == 1 && event.steps == 1000 && !query);
    CHECK(input_parse("INPUT -5", &event, &query) == 1 && event.steps == -5);
    CHECK(input_parse("input click", &event, &query) == 1 && event.click);
    CHECK(input_parse("INPUT LONG", &event, &query) == 1 && event.click);
    const char *bad[] = {"INPUT +0", "INPUT +1001", "INPUT +", "INPUT CLICK extra", "INPUT 1", "INPUT -99999999999999"};
    for(unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) CHECK(input_parse(bad[i], &event, &query) == -1);
    CHECK(input_parse("INPUTS", &event, &query) == 0);
    CHECK(input_parse("LV STATS", &event, &query) == 0);
    puts("model, queue FIFO/full/wrap, button debounce/hold/wrap, QDEC and parser passed");
    return 0;
}
