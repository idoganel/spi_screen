#ifndef CC35_LV_CONF_LITE_H
#define CC35_LV_CONF_LITE_H

#include "config/lv_conf.h"

#undef LV_MEM_SIZE
#define LV_MEM_SIZE (16U * 1024U)
#undef LV_FONT_MONTSERRAT_20
#define LV_FONT_MONTSERRAT_20 0
#undef LV_FONT_MONTSERRAT_48
#define LV_FONT_MONTSERRAT_48 0
#undef LV_USE_ARC
#define LV_USE_ARC 0
#undef LV_USE_BAR
#define LV_USE_BAR 1
#undef LV_USE_IMAGE
#define LV_USE_IMAGE 0
#undef LV_USE_LZ4
#define LV_USE_LZ4 0
#undef LV_USE_SYSMON
#define LV_USE_SYSMON 0
#undef LV_USE_MEM_MONITOR
#define LV_USE_MEM_MONITOR 0
#undef LV_USE_PERF_MONITOR
#define LV_USE_PERF_MONITOR 0

#endif
