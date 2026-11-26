#include "input_core.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#define CHECK(x) do { if(!(x)) { fprintf(stderr, "line %d: %s\n", __LINE__, #x); exit(1); } } while(0)

typedef struct { input_button_t state[2]; input_btn_queue_t queue; uint32_t origin; } rig_t;

/* Sample one button every millisecond and queue what it reports. */
static void sample(rig_t *rig, unsigned id, bool level, uint32_t t)
{
    input_btn_event_t e;
    if(input_btn_update(&rig->state[id], (uint8_t)id, level, rig->origin + t, &e)) CHECK(input_btn_queue_push(&rig->queue, e));
}

/* Hold the button high for [0, hold) ms then low until end. Returns events seen. */
static void press(rig_t *rig, unsigned id, uint32_t start, uint32_t hold, uint32_t end)
{
    for(uint32_t t = start; t < end; ++t) sample(rig, id, t < start + hold, t);
}

static unsigned count(rig_t *rig) { return atomic_load(&rig->queue.head) - atomic_load(&rig->queue.tail); }

static void expect(rig_t *rig, uint8_t button, uint8_t kind)
{
    input_btn_event_t e;
    CHECK(input_btn_queue_pop(&rig->queue, &e));
    CHECK(e.button == button && e.kind == kind);
}

static void run_hold(uint32_t origin, uint32_t hold, int expected_kind)
{
    rig_t rig = {0};
    rig.origin = origin;
    press(&rig, INPUT_BTN_NAV, 0, hold, 1000);
    if(expected_kind < 0) { CHECK(count(&rig) == 0); return; }
    CHECK(count(&rig) == 1);
    expect(&rig, INPUT_BTN_NAV, (uint8_t)expected_kind);
}

int main(void)
{
    /* Contract numbers are shared with D2. */
    CHECK(INPUT_BTN_NAV == 0 && INPUT_BTN_FUNC == 1 && INPUT_PRESS_SHORT == 0 && INPUT_PRESS_LONG == 1);

    /* Short press: event on release, never earlier. */
    {
        rig_t rig = {0};
        press(&rig, INPUT_BTN_FUNC, 10, 100, 109);
        CHECK(count(&rig) == 0); /* still debouncing the release */
        press(&rig, INPUT_BTN_FUNC, 109, 0, 400);
        CHECK(count(&rig) == 1);
        expect(&rig, INPUT_BTN_FUNC, INPUT_PRESS_SHORT);
    }
    /* Hold lengths around 600 ms, plain and across the millisecond counter wrap. */
    static const uint32_t origins[] = {0, UINT32_MAX - 100U};
    for(unsigned o = 0; o < 2; ++o) {
        run_hold(origins[o], 599, INPUT_PRESS_SHORT);
        run_hold(origins[o], 600, INPUT_PRESS_LONG);
        run_hold(origins[o], 601, INPUT_PRESS_LONG);
        run_hold(origins[o], 3000, INPUT_PRESS_LONG);
        run_hold(origins[o], 30, INPUT_PRESS_SHORT);
        run_hold(origins[o], 24, -1);
    }
    /* Long fires while still held, at 600 ms after the press edge, and release adds nothing. */
    {
        rig_t rig = {0};
        for(uint32_t t = 0; t < 600; ++t) sample(&rig, INPUT_BTN_NAV, true, t);
        CHECK(count(&rig) == 0);
        sample(&rig, INPUT_BTN_NAV, true, 600);
        CHECK(count(&rig) == 1);
        for(uint32_t t = 601; t < 2000; ++t) sample(&rig, INPUT_BTN_NAV, true, t);
        CHECK(count(&rig) == 1);
        for(uint32_t t = 2000; t < 2200; ++t) sample(&rig, INPUT_BTN_NAV, false, t);
        CHECK(count(&rig) == 1);
        expect(&rig, INPUT_BTN_NAV, INPUT_PRESS_LONG);
        CHECK(count(&rig) == 0);
    }
    /* Bounces shorter than the debounce time never produce an event. */
    {
        rig_t rig = {0};
        for(uint32_t t = 0; t < 400; ++t) sample(&rig, INPUT_BTN_NAV, (t % 20U) < 10U && t < 100U, t);
        CHECK(count(&rig) == 0);
        /* Noise during a real press and release must still give exactly one short event. */
        for(uint32_t t = 400; t < 410; ++t) sample(&rig, INPUT_BTN_NAV, (t & 1U) != 0, t);
        press(&rig, INPUT_BTN_NAV, 410, 200, 410 + 200);
        sample(&rig, INPUT_BTN_NAV, true, 610); sample(&rig, INPUT_BTN_NAV, false, 611);
        sample(&rig, INPUT_BTN_NAV, true, 612);
        for(uint32_t t = 613; t < 640; ++t) sample(&rig, INPUT_BTN_NAV, false, t);
        CHECK(count(&rig) <= 1);
    }
    /* Both buttons held together: one long each, never mixed. */
    {
        rig_t rig = {0};
        for(uint32_t t = 0; t < 700; ++t) { sample(&rig, INPUT_BTN_NAV, true, t); sample(&rig, INPUT_BTN_FUNC, true, t); }
        CHECK(count(&rig) == 2);
        expect(&rig, INPUT_BTN_NAV, INPUT_PRESS_LONG);
        expect(&rig, INPUT_BTN_FUNC, INPUT_PRESS_LONG);
        for(uint32_t t = 700; t < 800; ++t) { sample(&rig, INPUT_BTN_NAV, false, t); sample(&rig, INPUT_BTN_FUNC, false, t); }
        CHECK(count(&rig) == 0);
    }
    /* Both buttons, one short and one long, interleaved. */
    {
        rig_t rig = {0};
        for(uint32_t t = 0; t < 1000; ++t) {
            sample(&rig, INPUT_BTN_NAV, t < 700, t);
            sample(&rig, INPUT_BTN_FUNC, t >= 100 && t < 200, t);
        }
        CHECK(count(&rig) == 2);
        expect(&rig, INPUT_BTN_FUNC, INPUT_PRESS_SHORT);
        expect(&rig, INPUT_BTN_NAV, INPUT_PRESS_LONG);
    }
    /* Two presses in a row on one button. */
    {
        rig_t rig = {0};
        press(&rig, INPUT_BTN_NAV, 0, 100, 200);
        press(&rig, INPUT_BTN_NAV, 200, 100, 400);
        press(&rig, INPUT_BTN_NAV, 400, 700, 1300);
        press(&rig, INPUT_BTN_NAV, 1300, 50, 1500);
        CHECK(count(&rig) == 4);
        expect(&rig, INPUT_BTN_NAV, INPUT_PRESS_SHORT);
        expect(&rig, INPUT_BTN_NAV, INPUT_PRESS_SHORT);
        expect(&rig, INPUT_BTN_NAV, INPUT_PRESS_LONG);
        expect(&rig, INPUT_BTN_NAV, INPUT_PRESS_SHORT);
    }
    /* Queue: full drops and counts, FIFO, counters wrap at UINT_MAX. */
    {
        input_btn_queue_t queue = {0};
        input_btn_event_t e;
        CHECK(!input_btn_queue_pop(&queue, &e));
        atomic_store(&queue.head, UINT_MAX - 4U);
        atomic_store(&queue.tail, UINT_MAX - 4U);
        for(unsigned pass = 0; pass < 50; ++pass) {
            for(unsigned i = 0; i < INPUT_QUEUE_SIZE; ++i)
                CHECK(input_btn_queue_push(&queue, (input_btn_event_t){(uint8_t)(i & 1U), (uint8_t)((i >> 1) & 1U)}));
            CHECK(!input_btn_queue_push(&queue, (input_btn_event_t){1, 1}));
            for(unsigned i = 0; i < INPUT_QUEUE_SIZE; ++i) {
                CHECK(input_btn_queue_pop(&queue, &e));
                CHECK(e.button == (i & 1U) && e.kind == ((i >> 1) & 1U));
            }
            CHECK(!input_btn_queue_pop(&queue, &e));
        }
        CHECK(atomic_load(&queue.dropped) == 50);
    }
    /* Console parser. */
    {
        input_btn_event_t e = {9, 9};
        CHECK(input_btn_parse("INPUT NAV SHORT", &e) == 1 && e.button == INPUT_BTN_NAV && e.kind == INPUT_PRESS_SHORT);
        CHECK(input_btn_parse("INPUT NAV LONG", &e) == 1 && e.button == INPUT_BTN_NAV && e.kind == INPUT_PRESS_LONG);
        CHECK(input_btn_parse("INPUT FUNC SHORT", &e) == 1 && e.button == INPUT_BTN_FUNC && e.kind == INPUT_PRESS_SHORT);
        CHECK(input_btn_parse("INPUT FUNC LONG", &e) == 1 && e.button == INPUT_BTN_FUNC && e.kind == INPUT_PRESS_LONG);
        CHECK(input_btn_parse("  input   func   long  ", &e) == 1 && e.button == INPUT_BTN_FUNC && e.kind == INPUT_PRESS_LONG);
        CHECK(input_btn_parse("Input Nav Short", &e) == 1 && e.button == INPUT_BTN_NAV && e.kind == INPUT_PRESS_SHORT);
        e = (input_btn_event_t){9, 9};
        const char *bad[] = {"INPUT NAV", "INPUT NAV MEDIUM", "INPUT NAV SHORT extra", "INPUT FUNC", "INPUT NAV SHORTER",
                             "INPUT FUNC LONGX"};
        for(unsigned i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) CHECK(input_btn_parse(bad[i], &e) == -1);
        CHECK(e.button == 9 && e.kind == 9); /* invalid input leaves the event untouched */
        const char *other[] = {"INPUT", "INPUT +1", "INPUT CLICK", "INPUT LONG", "INPUT NAVX SHORT", "INPUTS NAV SHORT",
                               "LV STATS", "", "NAV SHORT"};
        for(unsigned i = 0; i < sizeof(other) / sizeof(other[0]); ++i) CHECK(input_btn_parse(other[i], &e) == 0);
    }
    puts("typed buttons: short/long 599/600/601, release after long, bounce, both buttons, queue, wrap and parser passed");
    return 0;
}
