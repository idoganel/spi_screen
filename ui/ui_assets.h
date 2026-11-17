#ifndef UI_ASSETS_H
#define UI_ASSETS_H
#include "lvgl.h"

typedef int (*ui_assets_provider_t)(void *context, uint32_t frame);
typedef struct {
    const char *id;
    uint32_t frames, fps_num, fps_den;
    lv_image_dsc_t animation, image;
    ui_assets_provider_t provide;
    void *context;
} ui_assets_source_t;
/* Provider owns retained pixels; call only after the previous refresh drains. */
int ui_assets_create(lv_display_t *display, const ui_assets_source_t *source);
void ui_assets_stop(void);
#endif
