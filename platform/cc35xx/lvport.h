#ifndef LVPORT_H
#define LVPORT_H
int lvport_start(void);
/* Console task only; serializes one request and waits for its completion. */
int lvport_console_command(const char *line);
void lvport_help(void);
int lvport_asset_pause(void);
#if CC35_HSM_I2S_TEST
int lvport_assets_running(void);
#endif
void lvport_asset_return(int was_paused);
#endif
