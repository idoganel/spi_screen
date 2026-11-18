#include "input.h"
#include "encoder.h"
#include "ti_drivers_config.h"
#include <stdio.h>
#include <FreeRTOS.h>
#include <task.h>
#include <queue.h>
#include <ti/drivers/GPIO.h>

#ifndef CC35_ENCODER
#define CC35_ENCODER 0
#endif
static input_queue_t input_events;
static input_button_t input_buttons[3];
static atomic_uint input_levels, input_raw, input_double, input_push;
static StaticTask_t input_task_state;
static TaskHandle_t input_task_handle;
static StackType_t input_stack[512] __attribute__((section(".internalRAM.bss.inputstack"), aligned(8)));
/* Console injection is serialized into the sole event producer, never MPSC. */
static StaticQueue_t input_request_state, input_reply_state;
static uint8_t input_request_storage[sizeof(input_event_t)], input_reply_storage[1];
static QueueHandle_t input_requests, input_replies;

static void input_publish(input_event_t event)
{
    if(event.steps || event.click) (void)input_queue_push(&input_events, event);
}

static void input_task(void *arg)
{
    (void)arg;
#if CC35_ENCODER
    encoder_init();
    uint32_t previous = encoder_raw();
    int32_t residue = 0;
#endif
    for(;;) {
        uint32_t now = (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS;
        unsigned levels = GPIO_read(CONFIG_INPUT_PLUS) | (GPIO_read(CONFIG_INPUT_MINUS) << 1);
        atomic_store(&input_levels, levels);
        input_publish(input_button_update(&input_buttons[0], (levels & 1U) != 0, now, 1));
        input_publish(input_button_update(&input_buttons[1], (levels & 2U) != 0, now, -1));
#if CC35_ENCODER
#ifdef CONFIG_INPUT_PUSH
        bool push = GPIO_read(CONFIG_INPUT_PUSH) == 0;
        atomic_store(&input_push, push ? 1U : 0U);
        input_event_t press = input_button_update(&input_buttons[2], push, now, 1);
        if(press.steps) { press.steps = 0; press.click = true; }
        input_publish(press);
#endif
        uint32_t raw = encoder_raw();
        atomic_store(&input_raw, raw);
        atomic_store(&input_double, (unsigned)encoder_double_transition());
        int steps = input_encoder_steps(&previous, &residue, raw, encoder_width());
        if(steps) {
            if(steps > 1000) steps = 1000;
            if(steps < -1000) steps = -1000;
            input_publish((input_event_t){(int16_t)steps, false});
        }
#endif
        input_event_t injection;
        if(xQueueReceive(input_requests, &injection, 0) == pdTRUE) {
            uint8_t accepted = input_queue_push(&input_events, injection) ? 1 : 0;
            xQueueSend(input_replies, &accepted, portMAX_DELAY);
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

int input_start(void)
{
    input_requests = xQueueCreateStatic(1, sizeof(input_event_t), input_request_storage, &input_request_state);
    input_replies = xQueueCreateStatic(1, 1, input_reply_storage, &input_reply_state);
    if(!input_requests || !input_replies) return -1;
    input_task_handle = xTaskCreateStatic(input_task, "input", 512, NULL, 1, input_stack, &input_task_state);
    return input_task_handle ? 0 : -1;
}

bool input_read(input_event_t *event) { return input_queue_pop(&input_events, event); }

bool input_inject(input_event_t event)
{
    uint8_t accepted;
    if(!input_requests || !input_replies) return false;
    xQueueSend(input_requests, &event, portMAX_DELAY);
    xQueueReceive(input_replies, &accepted, portMAX_DELAY);
    return accepted != 0;
}

void input_report(char *out, size_t capacity)
{
    unsigned head = atomic_load(&input_events.head), tail = atomic_load(&input_events.tail);
    unsigned levels = atomic_load(&input_levels);
    TaskStatus_t status;
    vTaskGetInfo(input_task_handle, &status, pdTRUE, eInvalid);
    snprintf(out, capacity, "INPUT encoder=%u raw=%lu double=%u buttons=%u,%u push=%u queued=%u accepted=%u consumed=%u dropped=%u stack_free_min=%lu/2048\r\n",
        CC35_ENCODER, (unsigned long)atomic_load(&input_raw), atomic_load(&input_double),
        levels & 1U, (levels >> 1) & 1U, atomic_load(&input_push), head - tail, head, tail, atomic_load(&input_events.dropped),
        (unsigned long)(status.usStackHighWaterMark * sizeof(StackType_t)));
}
