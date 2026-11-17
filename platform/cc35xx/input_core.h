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
#endif
