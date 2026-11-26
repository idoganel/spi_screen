#include "input.h"
#include "ti_drivers_config.h"
#include <stdio.h>
#include <FreeRTOS.h>
#include <task.h>
#include <queue.h>
#include <ti/drivers/GPIO.h>

/* The hardware encoder (GPT1 QDEC on GPIO10/11) was removed on 2026-11-26: GPT1 and
 * those pins now serve the fan tach and LCD reset. Input is the two buttons only. */
static input_queue_t input_events;
static input_button_t input_buttons[2];
static atomic_uint input_levels;
static StaticTask_t input_task_state;
static TaskHandle_t input_task_handle;
static StackType_t input_stack[512] __attribute__((section(".internalRAM.bss.inputstack"), aligned(8)));
/* Console injection is serialized into the sole event producer, never MPSC. */
static StaticQueue_t input_request_state, input_reply_state;
typedef struct { bool typed; input_event_t encoder; input_btn_event_t button; } input_request_t;
static uint8_t input_request_storage[sizeof(input_request_t)], input_reply_storage[1];
static input_btn_queue_t input_btn_events;
static QueueHandle_t input_requests, input_replies;

/* Only the legacy two-button stand-in publishes encoder events; with the typed button path
 * nothing calls it (it would be an unused-function warning). */
#if !CC35_INPUT_BTN_EVENTS
static void input_publish(input_event_t event)
{
    if(event.steps || event.click) (void)input_queue_push(&input_events, event);
}
#endif

static void input_task(void *arg)
{
    (void)arg;
    for(;;) {
        uint32_t now = (uint32_t)xTaskGetTickCount() * portTICK_PERIOD_MS;
        unsigned levels = GPIO_read(CONFIG_INPUT_PLUS) | (GPIO_read(CONFIG_INPUT_MINUS) << 1);
        atomic_store(&input_levels, levels);
#if CC35_INPUT_BTN_EVENTS
        for(unsigned id = 0; id < 2; ++id) {
            input_btn_event_t pressed;
            if(input_btn_update(&input_buttons[id], (uint8_t)id, ((levels >> id) & 1U) != 0, now, &pressed))
                (void)input_btn_queue_push(&input_btn_events, pressed);
        }
#else
        input_publish(input_button_update(&input_buttons[0], (levels & 1U) != 0, now, 1));
        input_publish(input_button_update(&input_buttons[1], (levels & 2U) != 0, now, -1));
#endif
        input_request_t injection;
        if(xQueueReceive(input_requests, &injection, 0) == pdTRUE) {
            uint8_t accepted = injection.typed ? (input_btn_queue_push(&input_btn_events, injection.button) ? 1 : 0)
                                               : (input_queue_push(&input_events, injection.encoder) ? 1 : 0);
            xQueueSend(input_replies, &accepted, portMAX_DELAY);
        }
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

int input_start(void)
{
    input_requests = xQueueCreateStatic(1, sizeof(input_request_t), input_request_storage, &input_request_state);
    input_replies = xQueueCreateStatic(1, 1, input_reply_storage, &input_reply_state);
    if(!input_requests || !input_replies) return -1;
    input_task_handle = xTaskCreateStatic(input_task, "input", 512, NULL, 1, input_stack, &input_task_state);
    return input_task_handle ? 0 : -1;
}

bool input_read(input_event_t *event) { return input_queue_pop(&input_events, event); }

static bool input_submit(const input_request_t *request)
{
    uint8_t accepted;
    if(!input_requests || !input_replies) return false;
    xQueueSend(input_requests, request, portMAX_DELAY);
    xQueueReceive(input_replies, &accepted, portMAX_DELAY);
    return accepted != 0;
}

bool input_inject(input_event_t event)
{
    input_request_t request = {false, event, {0, 0}};
    return input_submit(&request);
}

bool input_btn_pop(input_btn_event_t *event) { return input_btn_queue_pop(&input_btn_events, event); }

bool input_btn_inject(input_btn_event_t event)
{
    input_request_t request = {true, {0, false}, event};
    return input_submit(&request);
}

void input_report(char *out, size_t capacity)
{
    unsigned head = atomic_load(&input_events.head), tail = atomic_load(&input_events.tail);
    unsigned bhead = atomic_load(&input_btn_events.head), btail = atomic_load(&input_btn_events.tail);
    unsigned levels = atomic_load(&input_levels);
    TaskStatus_t status;
    vTaskGetInfo(input_task_handle, &status, pdTRUE, eInvalid);
    snprintf(out, capacity, "INPUT buttons=%u,%u queued=%u accepted=%u consumed=%u dropped=%u stack_free_min=%lu/2048 btn_events=%u btn_queued=%u btn_accepted=%u btn_consumed=%u btn_dropped=%u\r\n",
        levels & 1U, (levels >> 1) & 1U, head - tail, head, tail, atomic_load(&input_events.dropped),
        (unsigned long)(status.usStackHighWaterMark * sizeof(StackType_t)),
        CC35_INPUT_BTN_EVENTS, bhead - btail, bhead, btail, atomic_load(&input_btn_events.dropped));
}
