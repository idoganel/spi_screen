#ifndef PLAY_STOP_H
#define PLAY_STOP_H
/* PS1: POST /asset/stop and the play loops' stop check. The default product image has about
 * 220 bytes of signed-flash headroom above the 64 KiB floor (fw_audit.py), and the stop path
 * costs about 450, so on the target it is built only into the demo image (LVGL demos linked,
 * floor 0), where the PC panel needs it. Host builds and tests always have it. Define
 * CC35_PLAY_STOP=0/1 to override. */
#ifndef CC35_PLAY_STOP
#if defined(SPI_TARGET_CC35)
#if defined(CC35_LVGL_DEMOS) && CC35_LVGL_DEMOS
#define CC35_PLAY_STOP 1
#else
#define CC35_PLAY_STOP 0
#endif
#else
#define CC35_PLAY_STOP 1
#endif
#endif
#endif
