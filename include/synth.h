#pragma once

#include "wav.h"
#include <stdint.h>

typedef enum {
    WAVE_SINE = 0,
    WAVE_SQUARE,
    WAVE_TRIANGLE,
    WAVE_SAW,
    WAVE_NOISE,
    WAVE_PLUCK,
    WAVE_FM
} WaveType;

double synth_sample(WaveType type, double phase, double t_sec, uint32_t *rng_state);
const char *synth_wave_name(WaveType type);
int wav_synth_generate(WavAudio *audio, WaveType type, double freq_hz, double duration_sec, uint32_t sample_rate);
