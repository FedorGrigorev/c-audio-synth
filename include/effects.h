#pragma once
#define EFFECTS_H

#include "wav.h"
#include <stdint.h>

int16_t clamp_int16(int32_t value);
int wav_volume(WavAudio *audio, double gain);
int wav_fade(WavAudio *audio, double fade_in_sec, double fade_out_sec);
int wav_echo(WavAudio *audio, uint32_t delay_ms, double decay);
int wav_reverse(WavAudio *audio);
int wav_tremolo(WavAudio *audio, double rate_hz, double depth);
int wav_overdrive(WavAudio *audio, double drive);
int wav_bitcrush(WavAudio *audio, uint8_t target_bits, uint32_t downsample);
int wav_slowed_reverb(WavAudio *audio, double speed, double wet);