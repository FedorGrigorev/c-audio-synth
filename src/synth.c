#include "synth.h"

#include <math.h>

int wav_synth_generate(WavAudio *audio, WaveType type, double freq_hz, double duration_sec, uint32_t sample_rate) {
    if (!audio || freq_hz <= 0.0 || duration_sec <= 0.0 || sample_rate == 0) {
        return -1;
    }

    size_t num_samples = (size_t)(duration_sec * sample_rate);
    if (num_samples == 0 || wav_create(audio, sample_rate, 1, num_samples) != 0) {
        return -1;
    }

    const double two_pi = 2.0 * 3.14159265358979323846;
    const double amplitude = 24000.0;

    for (size_t i = 0; i < num_samples; i++) {
        double t = (double)i / sample_rate;
        double phase = fmod(t * freq_hz, 1.0);
        double value = 0.0;

        switch (type) {
            case WAVE_SINE:
                value = sin(two_pi * freq_hz * t);
                break;
            case WAVE_SQUARE:
                value = (phase < 0.5) ? 1.0 : -1.0;
                break;
            case WAVE_TRIANGLE:
                value = 4.0 * fabs(phase - 0.5) - 1.0;
                break;
            default:
                wav_free(audio);
                return -1;
        }

        audio->samples[i] = (int16_t)(value * amplitude);
    }

    return 0;
}