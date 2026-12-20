#pragma once

#include "wav.h"

int wav_trim(WavAudio *audio, double start_sec, double end_sec);
int wav_merge(WavAudio *dst, const WavAudio *a, const WavAudio *b);
int wav_mix(WavAudio *dst, const WavAudio *a, const WavAudio *b, double crossfade_sec);
