#include "draw_prof.h"
#include <string.h>
#include <stdio.h>

static draw_prof_state_t *draw_prof_active;
static draw_prof_state_t *(*draw_prof_context)(void);

void draw_prof_set_context(draw_prof_state_t *(*context)(void))
{
    draw_prof_context = context;
}

void draw_prof_start(draw_prof_state_t *state, draw_prof_clock_t clock)
{
    memset(state, 0, sizeof(*state));
    state->clock = clock;
    draw_prof_active = clock ? state : NULL;
}

void draw_prof_stop(void)
{
    if(draw_prof_active && (draw_prof_active->depth || draw_prof_active->skipped)) {
        ++draw_prof_active->mismatches;
    }
    draw_prof_active = NULL;
    draw_prof_context = NULL;
}

void draw_prof_begin(const char *tag)
{
    draw_prof_state_t *s = draw_prof_context ? draw_prof_context() : draw_prof_active;
    if(!s) return;
    if(s->depth == DRAW_PROF_DEPTH || s->skipped) {
        ++s->skipped;
        ++s->overflow;
        return;
    }
    unsigned i;
    for(i = 0; i < s->count && s->tags[i].tag != tag; ++i) { }
    if(i == s->count) {
        if(i < DRAW_PROF_TAGS) {
            s->tags[s->count++].tag = tag;
        }
        else ++s->overflow;
    }
    draw_prof_scope_t *scope = &s->stack[s->depth++];
    scope->tag = tag;
    scope->index = i;
    scope->children = 0;
    scope->start = s->clock();
}

void draw_prof_end(const char *tag)
{
    draw_prof_state_t *s = draw_prof_context ? draw_prof_context() : draw_prof_active;
    if(!s) return;
    if(s->skipped) { --s->skipped; return; }
    /* LVGL's separate BEGIN/END string literals need not share an address.
     * Pair scopes by nesting; pointer keys are taken only from BEGIN. */
    (void)tag;
    if(!s->depth) {
        ++s->mismatches;
        return;
    }
    uint32_t now = s->clock();
    draw_prof_scope_t *scope = &s->stack[--s->depth];
    uint32_t delta = now - scope->start;
    if(scope->index < DRAW_PROF_TAGS) {
        draw_prof_tag_t *entry = &s->tags[scope->index];
        ++entry->calls;
        entry->cycles += delta;
        if(delta >= scope->children) entry->self_cycles += delta - scope->children;
    }
    if(s->depth) s->stack[s->depth - 1].children += delta;
}

void draw_prof_merge(draw_prof_state_t *destination, const draw_prof_state_t *source)
{
    destination->overflow += source->overflow;
    destination->mismatches += source->mismatches + (source->depth || source->skipped ? 1U : 0U);
    for(unsigned i = 0; i < source->count; ++i) {
        unsigned j;
        for(j = 0; j < destination->count && destination->tags[j].tag != source->tags[i].tag; ++j) { }
        if(j == DRAW_PROF_TAGS) { ++destination->overflow; continue; }
        if(j == destination->count) {
            destination->tags[j].tag = source->tags[i].tag;
            ++destination->count;
        }
        destination->tags[j].cycles += source->tags[i].cycles;
        destination->tags[j].self_cycles += source->tags[i].self_cycles;
        destination->tags[j].calls += source->tags[i].calls;
    }
}

void draw_prof_report(const draw_prof_state_t *s, uint32_t hz, uint32_t frames,
                      uint64_t render_cycles, char *out, size_t capacity)
{
    unsigned order[DRAW_PROF_TAGS];
    if(!capacity) return;
    int n = snprintf(out, capacity,
        "PROF frames=%lu overflow=%lu mismatches=%lu inclusive_us/frame calls/frame self_us/frame self_render_pct tag\r\n",
        (unsigned long)frames, (unsigned long)s->overflow, (unsigned long)s->mismatches);
    size_t used = n > 0 ? (size_t)n : 0;
    for(unsigned i = 0; i < s->count; ++i) {
        unsigned j = i;
        while(j && s->tags[order[j - 1]].cycles < s->tags[i].cycles) {
            order[j] = order[j - 1];
            --j;
        }
        order[j] = i;
    }
    for(unsigned i = 0; i < s->count && i < 15 && used < capacity; ++i) {
        const draw_prof_tag_t *t = &s->tags[order[i]];
        double divisor = (double)hz * frames;
        n = snprintf(out + used, capacity - used, "%.2f %.3f %.2f %.2f %s\r\n",
            divisor ? (double)t->cycles * 1000000.0 / divisor : 0,
            frames ? (double)t->calls / frames : 0,
            divisor ? (double)t->self_cycles * 1000000.0 / divisor : 0,
            render_cycles ? (double)t->self_cycles * 100.0 / (double)render_cycles : 0, t->tag);
        if(n > 0) used += (size_t)n;
    }
}
