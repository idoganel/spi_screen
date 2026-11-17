#ifndef LVPORT_H
#define LVPORT_H
int lvport_start(void);
/* Console task only; serializes one request and waits for its completion. */
int lvport_console_command(const char *line);
void lvport_help(void);
int lvport_asset_pause(void);
void lvport_asset_return(int was_paused);
#endif
