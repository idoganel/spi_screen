#ifndef SIM_AUDIO_H
#define SIM_AUDIO_H
#include "asset_audio.h"
typedef struct sim_audio sim_audio_t;
sim_audio_t *sim_audio_start(const asset_entry_t *entry);
uint32_t sim_audio_position(sim_audio_t *audio);
int sim_audio_failed(sim_audio_t *audio);
void sim_audio_stop(sim_audio_t *audio);
#endif
