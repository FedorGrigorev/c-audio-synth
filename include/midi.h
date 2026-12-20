#pragma once

#include "synth.h"
#include "wav.h"
#include <stdint.h>

int midi_render(const char *path, WavAudio *audio, uint32_t sample_rate, WaveType voice, int auto_gm);
