#include <windows.h>
#include <mmsystem.h>
#include <stdlib.h>
#include <string.h>
#include "sim_audio.h"

#define SIM_AUDIO_RING 4U
#define SIM_AUDIO_FRAMES 256U
struct sim_audio {
    HWAVEOUT device;
    HANDLE thread, stop;
    WAVEHDR headers[SIM_AUDIO_RING];
    int16_t pcm[SIM_AUDIO_RING][SIM_AUDIO_FRAMES * 2U];
    asset_audio_t decoder;
    asset_entry_t entry;
    volatile LONG failed;
    uint32_t total;
};

static DWORD WINAPI sim_audio_worker(void *context)
{
    sim_audio_t *a = context;
    unsigned next = 0;
    while (WaitForSingleObject(a->stop, 1) == WAIT_TIMEOUT) {
        for (unsigned processed = 0; processed < SIM_AUDIO_RING; ++processed) {
            unsigned i = next;
            WAVEHDR *h = &a->headers[i];
            if (!(h->dwFlags & WHDR_DONE)) { break; }
            uint32_t n = asset_audio_read(&a->decoder, a->pcm[i], SIM_AUDIO_FRAMES);
            if (!n) { return 0; }
            h->dwBufferLength = n * 4U;
            if (waveOutWrite(a->device, h, sizeof(*h)) != MMSYSERR_NOERROR) {
                InterlockedExchange(&a->failed, 1); return 1;
            }
            next = (next + 1U) % SIM_AUDIO_RING;
        }
    }
    return 0;
}

sim_audio_t *sim_audio_start(const asset_entry_t *entry)
{
    sim_audio_t *a = calloc(1, sizeof(*a));
    if (!a) { return NULL; }
    a->entry = *entry;
    a->total = asset_audio_position(entry, entry->frames);
    asset_audio_begin(&a->decoder, &a->entry, 0);
    WAVEFORMATEX format = {0};
    format.wFormatTag = WAVE_FORMAT_PCM;
    format.nChannels = 2; format.nSamplesPerSec = entry->width;
    format.wBitsPerSample = 16; format.nBlockAlign = 4;
    format.nAvgBytesPerSec = entry->width * 4U;
    if (waveOutOpen(&a->device, WAVE_MAPPER, &format, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        free(a); return NULL;
    }
    waveOutPause(a->device);
    for (unsigned i = 0; i < SIM_AUDIO_RING; ++i) {
        WAVEHDR *h = &a->headers[i];
        uint32_t n = asset_audio_read(&a->decoder, a->pcm[i], SIM_AUDIO_FRAMES);
        h->lpData = (LPSTR)a->pcm[i]; h->dwBufferLength = n * 4U;
        if (waveOutPrepareHeader(a->device, h, sizeof(*h)) != MMSYSERR_NOERROR ||
            (n && waveOutWrite(a->device, h, sizeof(*h)) != MMSYSERR_NOERROR)) {
            sim_audio_stop(a); return NULL;
        }
    }
    a->stop = CreateEventW(NULL, TRUE, FALSE, NULL);
    if (a->stop) { a->thread = CreateThread(NULL, 0, sim_audio_worker, a, 0, NULL); }
    if (!a->thread) { sim_audio_stop(a); return NULL; }
    SetThreadPriority(a->thread, THREAD_PRIORITY_ABOVE_NORMAL);
    waveOutRestart(a->device);
    return a;
}

uint32_t sim_audio_position(sim_audio_t *a)
{
    MMTIME time = {0}; time.wType = TIME_SAMPLES;
    if (waveOutGetPosition(a->device, &time, sizeof(time)) != MMSYSERR_NOERROR) {
        InterlockedExchange(&a->failed, 1); return 0;
    }
    uint32_t n;
    if (time.wType == TIME_SAMPLES) { n = time.u.sample; }
    else if (time.wType == TIME_BYTES) { n = time.u.cb / 4U; }
    else if (time.wType == TIME_MS) { n = (uint32_t)((uint64_t)time.u.ms * a->entry.width / 1000U); }
    else { InterlockedExchange(&a->failed, 1); return 0; }
    return n > a->total ? a->total : n;
}
int sim_audio_failed(sim_audio_t *a) { return InterlockedCompareExchange(&a->failed, 0, 0) != 0; }
void sim_audio_stop(sim_audio_t *a)
{
    if (!a) { return; }
    if (a->thread) { SetEvent(a->stop); WaitForSingleObject(a->thread, INFINITE); CloseHandle(a->thread); }
    if (a->stop) { CloseHandle(a->stop); }
    waveOutReset(a->device);
    for (unsigned i = 0; i < SIM_AUDIO_RING; ++i) {
        if (a->headers[i].dwFlags & WHDR_PREPARED) { waveOutUnprepareHeader(a->device, &a->headers[i], sizeof(WAVEHDR)); }
    }
    waveOutClose(a->device); free(a);
}
