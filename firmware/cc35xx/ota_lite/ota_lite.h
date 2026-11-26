#ifndef CC35_OTA_LITE_H
#define CC35_OTA_LITE_H

void ota_lite_start(void);
void ota_lite_poll(void);
int ota_lite_command(char *line);

/* Safe to publish from the HTTP/update worker. Only the console task calls LVGL. */
void ota_lite_set_progress(unsigned percent);

#endif
