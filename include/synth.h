#pragma once
#define SYNTH_H

#include "wav.h"
#include <stdint.h>

typedef enum {
    WAVE_SINE,
    WAVE_SQUARE,
    WAVE_TRIANGLE
} WaveType;

int wav_synth_generate(WavAudio *audio, WaveType type, double freq_hz, double duration_sec, uint32_t sample_rate);

