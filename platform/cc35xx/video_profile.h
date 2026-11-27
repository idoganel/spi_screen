#ifndef VIDEO_PROFILE_H
#define VIDEO_PROFILE_H
#include "asset_playback.h"

#if CC35_VIDEO_PROFILE
void video_profile_begin(void);
void video_profile_record(const uint32_t profile[ASSET_PROFILE_COUNT]);
void video_profile_report(void);
int video_profile_mem(const asset_block_t *sample, uint8_t *psram);
#endif
#endif
