#include "synth.h"
#include "effects.h"
#include <math.h>

static const double TWO_PI = 6.28318530717958647692;

static uint32_t xorshift32(uint32_t *state) {
    uint32_t x = *state ? *state : 0x9E3779B9u;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x;
    return x;
}

double synth_sample(WaveType type, double phase, double t_sec, uint32_t *rng_state) {
    double p = phase - floor(phase);
    double w = TWO_PI * p;

    switch (type) {
        case WAVE_SINE:
            return sin(w);
        case WAVE_SQUARE:
            return p < 0.5 ? 1.0 : -1.0;
        case WAVE_TRIANGLE:
            return 1.0 - 4.0 * fabs(p - 0.5);
        case WAVE_SAW:
            return 2.0 * p - 1.0;
        case WAVE_NOISE: {
            uint32_t local = 0x12345678u;
            uint32_t *s = rng_state ? rng_state : &local;
            return ((double)(xorshift32(s) & 0xFFFFFFu) / 8388607.5) - 1.0;
        }
        case WAVE_PLUCK:
            return 0.65 * sin(w)
                 + 0.25 * exp(-4.0 * t_sec) * sin(2.0 * w)
                 + 0.10 * exp(-7.0 * t_sec) * sin(3.0 * w);
        case WAVE_FM:
            return sin(w + 1.8 * exp(-2.5 * t_sec) * sin(2.0 * w));
        default:
            return 0.0;
    }
}

const char *synth_wave_name(WaveType type) {
    switch (type) {
        case WAVE_SINE:     return "Sine";
        case WAVE_SQUARE:   return "Square";
        case WAVE_TRIANGLE: return "Triangle";
        case WAVE_SAW:      return "Sawtooth";
        case WAVE_NOISE:    return "Noise";
        case WAVE_PLUCK:    return "Pluck";
        case WAVE_FM:       return "FM Piano";
        default:            return "Unknown";
    }
}

int wav_synth_generate(WavAudio *audio, WaveType type, double freq_hz, double duration_sec, uint32_t sample_rate) {
    if (!audio || freq_hz <= 0.0 || duration_sec <= 0.0 || sample_rate == 0) {
        return -1;
    }

    size_t num_samples = (size_t)(duration_sec * sample_rate);
    if (num_samples == 0 || wav_create(audio, sample_rate, 1, num_samples) != 0) {
        return -1;
    }

    size_t fade_len = (size_t)(0.005 * sample_rate);
    if (fade_len > num_samples / 2) fade_len = num_samples / 2;

    double phase = 0.0;
    double step = freq_hz / (double)sample_rate;
    uint32_t rng = 0xC0FFEE11u;

    for (size_t i = 0; i < num_samples; i++) {
        double t = (double)i / (double)sample_rate;
        double env = 1.0;
        if (fade_len > 0) {
            if (i < fade_len) env = (double)i / (double)fade_len;
            else if (i >= num_samples - fade_len) env = (double)(num_samples - 1 - i) / (double)fade_len;
        }
        double s = synth_sample(type, phase, t, &rng) * env * 0.75 * 32767.0;
        audio->samples[i] = clamp_int16((int32_t)s);
        phase += step;
        if (phase >= 1.0) phase -= floor(phase);
    }

    return 0;
}
