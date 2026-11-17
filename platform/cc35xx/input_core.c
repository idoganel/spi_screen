#include "input_core.h"
#include <ctype.h>
#include <string.h>

#if defined(SPI_TARGET_CC35)
_Static_assert(ATOMIC_INT_LOCK_FREE == 2, "Target input queue requires lock-free unsigned atomics");
#endif

bool input_queue_push(input_queue_t *queue, input_event_t event)
{
    unsigned head = atomic_load_explicit(&queue->head, memory_order_relaxed);
    unsigned tail = atomic_load_explicit(&queue->tail, memory_order_acquire);
    if(head - tail == INPUT_QUEUE_SIZE) {
        unsigned dropped = atomic_load_explicit(&queue->dropped, memory_order_relaxed);
        atomic_store_explicit(&queue->dropped, dropped + 1, memory_order_relaxed);
        return false;
    }
    queue->events[head % INPUT_QUEUE_SIZE] = event;
    atomic_store_explicit(&queue->head, head + 1, memory_order_release);
    return true;
}

bool input_queue_pop(input_queue_t *queue, input_event_t *event)
{
    unsigned tail = atomic_load_explicit(&queue->tail, memory_order_relaxed);
    unsigned head = atomic_load_explicit(&queue->head, memory_order_acquire);
    if(head == tail) return false;
    *event = queue->events[tail % INPUT_QUEUE_SIZE];
    atomic_store_explicit(&queue->tail, tail + 1, memory_order_release);
    return true;
}

input_event_t input_button_update(input_button_t *button, bool level, uint32_t now_ms, int direction)
{
    input_event_t event = {0, false};
    if(level != button->raw) {
        button->raw = level;
        button->changed_ms = now_ms;
    }
    if(level != button->stable && now_ms - button->changed_ms >= 25U) {
        button->stable = level;
        if(level) {
            button->pressed_ms = now_ms;
            button->long_sent = false;
        }
        else if(!button->long_sent) event.steps = (int16_t)direction;
    }
    if(button->stable && !button->long_sent && now_ms - button->pressed_ms >= 600U) {
        button->long_sent = true;
        event.steps = 0;
        event.click = true;
    }
    return event;
}

int input_encoder_steps(uint32_t *previous, int32_t *residue, uint32_t raw, unsigned width)
{
    uint32_t mask = width == 32 ? UINT32_MAX : (UINT32_C(1) << width) - 1U;
    uint32_t diff = (raw - *previous) & mask;
    uint32_t sign = UINT32_C(1) << (width - 1U);
    int32_t delta = (diff & sign) ? -(int32_t)((~diff) & mask) - 1 : (int32_t)diff;
    *previous = raw;
    /* Four phase transitions per detent. Wide math also handles counter jumps. */
    int64_t total = (int64_t)*residue + delta;
    int steps = (int)(total / 4);
    *residue = (int32_t)(total % 4);
    return steps;
}

int input_parse(const char *line, input_event_t *event, bool *query)
{
    char word[6];
    unsigned i = 0;
    while(isspace((unsigned char)*line)) ++line;
    while(*line && !isspace((unsigned char)*line) && i < 5) word[i++] = (char)toupper((unsigned char)*line++);
    word[i] = 0;
    if(strcmp(word, "INPUT") || (*line && !isspace((unsigned char)*line))) return 0;
    while(isspace((unsigned char)*line)) ++line;
    *query = !*line;
    *event = (input_event_t){0, false};
    if(*query) return 1;
    if(*line == '+' || *line == '-') {
        bool negative = *line++ == '-';
        unsigned n = 0;
        if(!isdigit((unsigned char)*line)) return -1;
        while(isdigit((unsigned char)*line)) {
            n = n * 10U + (unsigned)(*line++ - '0');
            if(n > 1000U) return -1;
        }
        if(!n) return -1;
        event->steps = (int16_t)(negative ? -(int)n : (int)n);
    }
    else {
        i = 0;
        while(*line && !isspace((unsigned char)*line) && i < 5) word[i++] = (char)toupper((unsigned char)*line++);
        word[i] = 0;
        if(strcmp(word, "CLICK") && strcmp(word, "LONG")) return -1;
        event->click = true;
    }
    while(isspace((unsigned char)*line)) ++line;
    return *line ? -1 : 1;
}
