#ifndef INPUT_CORE_H
#define INPUT_CORE_H
#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>

#define INPUT_QUEUE_SIZE 16U
typedef struct { int16_t steps; bool click; } input_event_t;
/* One producer (input task), one consumer (LVGL). Counters wrap modulo 2^32. */
typedef struct {
    input_event_t events[INPUT_QUEUE_SIZE];
    atomic_uint head, tail, dropped;
} input_queue_t;
typedef struct {
    bool raw, stable, long_sent;
    uint32_t changed_ms, pressed_ms;
} input_button_t;

bool input_queue_push(input_queue_t *queue, input_event_t event);
bool input_queue_pop(input_queue_t *queue, input_event_t *event);
/* Short release generates one step; a 600 ms hold generates only one click. */
input_event_t input_button_update(input_button_t *button, bool level, uint32_t now_ms, int direction);
int input_encoder_steps(uint32_t *previous, int32_t *residue, uint32_t raw, unsigned width);
/* 1 = INPUT command, -1 = invalid INPUT, 0 = another command. */
int input_parse(const char *line, input_event_t *event, bool *query);

/* Typed two-button path (D1). Selected in the firmware by CC35_INPUT_BTN_EVENTS (default 1);
 * with 0 the glue keeps the old stand-in encoder behaviour. The portable core below is always built.
 * Numbers are shared with D2's ui_btn_event_t; do not change them. */
#ifndef CC35_INPUT_BTN_EVENTS
#define CC35_INPUT_BTN_EVENTS 1
#endif
#define INPUT_BTN_NAV   0   /* BTN-1, GPIO2, active high */
#define INPUT_BTN_FUNC  1   /* BTN-2, GPIO36 */
#define INPUT_PRESS_SHORT 0
#define INPUT_PRESS_LONG  1
#define INPUT_DEBOUNCE_MS 25U
#define INPUT_LONG_MS     600U
typedef struct { uint8_t button; uint8_t kind; } input_btn_event_t;
/* Same SPSC rules as input_queue_t: one producer (input task), one consumer (LVGL); counters wrap. */
typedef struct {
    input_btn_event_t events[INPUT_QUEUE_SIZE];
    atomic_uint head, tail, dropped;
} input_btn_queue_t;

bool input_btn_queue_push(input_btn_queue_t *queue, input_btn_event_t event);
bool input_btn_queue_pop(input_btn_queue_t *queue, input_btn_event_t *event);
/* Feed one sample of one button. Returns true and fills *event when an event is due:
 * LONG as soon as the debounced hold reaches INPUT_LONG_MS while the pad is still high (release
 * then gives nothing); SHORT on debounced release when the hold (press to release edge) was shorter.
 * The hold is timed from the physical press edge (first sample high), so LONG fires 600 ms after it. */
bool input_btn_update(input_button_t *button, uint8_t id, bool level, uint32_t now_ms, input_btn_event_t *event);
/* 1 = "INPUT NAV|FUNC SHORT|LONG" (case-insensitive), -1 = malformed NAV/FUNC form, 0 = not ours. */
int input_btn_parse(const char *line, input_btn_event_t *event);
#endif
