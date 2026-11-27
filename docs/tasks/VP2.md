# Task VP2 (planned, spec to be finalized after VP1 board results): Per-band delta coding

**Status:** placeholder. VP1's measurements decide whether this is worth it: PSRAM read/write MB/s and decode MB/s from each memory.

## Idea (host measurement, Claude, 2026-11-27)

Today each 240×34 RGB565 band is stored as SKIP (identical to the previous frame), LZ4 or RAW. Natural video almost never repeats a whole band, so nearly every band is stored in full. Measured with Python `lz4` on the owner's clips (10 s, 240×240 center crop, today's scheme modelled per band):

| Clip | Pre-filter | Today | XOR with previous frame + LZ4 | Per-band best of intra / XOR |
|---|---|---|---|---|
| YouTube cut, 30 fps | none | 100% | 57% | **54%** |
| YouTube cut | 4-bit | 100% | 64% | 57% |
| YouTube cut | denoise + 4-bit | 100% | 62% | 57% |
| AI clip (camera moves), 24 fps | none | 100% | 107% | 90% |
| AI clip | denoise + 4-bit | 100% | 110% | 88% |

Relative to today's unfiltered size, denoise + 4-bit + per-band best comes to about 36% (YouTube) and 53% (AI clip). The owner dropped the AI clip (2026-11-27).

## Scope when finalized

- A pack format revision: a per-band `XOR-LZ4` codec. The encoder picks intra or XOR per band.
- The decoder keeps the previous frame where the CPU can read it: PSRAM, 115,200 B. That's about 7 MB/s extra PSRAM traffic at 30 fps, so VP1 must show that's affordable.
- Host model and decoder equivalence tests. Board A/B against VP1's best configuration on the 4-bit real clip.
