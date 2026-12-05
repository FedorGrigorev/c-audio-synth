#include "effects.h"
#include <math.h>
#include <stdlib.h>

int16_t clamp_int16(int32_t value) {
    if (value > 32767) return 32767;
    if (value < -32768) return -32768;
    return (int16_t)value;
}

int wav_volume(WavAudio *audio, double gain) {
    if (!audio || !audio->samples || gain < 0.0) return -1;

    for (size_t i = 0; i < audio->num_samples; i++) {
        audio->samples[i] = clamp_int16((int32_t)(audio->samples[i] * gain));
    }
    return 0;
}

int wav_fade(WavAudio *audio, double fade_in_sec, double fade_out_sec) {
    if (!audio || !audio->samples || fade_in_sec < 0.0 || fade_out_sec < 0.0) return -1;

    uint16_t ch = audio->format.num_channels;
    uint32_t rate = audio->format.sample_rate;
    if (ch == 0 || rate == 0) return -1;

    size_t total_frames = audio->num_samples / ch;
    size_t in_frames = (size_t)(fade_in_sec * rate);
    size_t out_frames = (size_t)(fade_out_sec * rate);
    if (in_frames > total_frames) in_frames = total_frames;
    if (out_frames > total_frames) out_frames = total_frames;

    for (size_t f = 0; f < total_frames; f++) {
        double mult = 1.0;
        if (in_frames > 0 && f < in_frames) mult *= (double)f / in_frames;
        if (out_frames > 0 && f >= total_frames - out_frames) {
            mult *= (double)(total_frames - 1 - f) / out_frames;
        }
        for (uint16_t c = 0; c < ch; c++) {
            size_t idx = f * ch + c;
            audio->samples[idx] = clamp_int16((int32_t)(audio->samples[idx] * mult));
        }
    }
    return 0;
}

int wav_echo(WavAudio *audio, uint32_t delay_ms, double decay) {
    if (!audio || !audio->samples || decay < 0.0 || decay > 1.0) return -1;
    if (delay_ms == 0 || decay == 0.0) return 0;

    uint16_t ch = audio->format.num_channels;
    uint32_t rate = audio->format.sample_rate;
    size_t delay_samples = (size_t)((rate * (double)delay_ms) / 1000.0) * ch;
    if (delay_samples == 0) return 0;

    int16_t *ring = calloc(delay_samples, sizeof(int16_t));
    if (!ring) return -1;

    size_t idx = 0;
    for (size_t i = 0; i < audio->num_samples; i++) {
        int16_t out = clamp_int16((int32_t)audio->samples[i] + (int32_t)(ring[idx] * decay));
        audio->samples[i] = out;
        ring[idx] = out;
        idx = (idx + 1) % delay_samples;
    }

    free(ring);
    return 0;
}

int wav_reverse(WavAudio *audio) {
    if (!audio || !audio->samples || audio->format.num_channels == 0) return -1;

    uint16_t ch = audio->format.num_channels;
    size_t total_frames = audio->num_samples / ch;

    for (size_t f = 0; f < total_frames / 2; f++) {
        size_t opp = total_frames - 1 - f;
        for (uint16_t c = 0; c < ch; c++) {
            int16_t tmp = audio->samples[f * ch + c];
            audio->samples[f * ch + c] = audio->samples[opp * ch + c];
            audio->samples[opp * ch + c] = tmp;
        }
    }
    return 0;
}

int wav_tremolo(WavAudio *audio, double rate_hz, double depth) {
    if (!audio || !audio->samples || rate_hz <= 0.0 || depth < 0.0 || depth > 1.0) return -1;

    uint16_t ch = audio->format.num_channels;
    uint32_t rate = audio->format.sample_rate;
    if (ch == 0 || rate == 0) return -1;

    const double two_pi = 2.0 * 3.14159265358979323846;
    size_t total_frames = audio->num_samples / ch;

    for (size_t f = 0; f < total_frames; f++) {
        double t = (double)f / rate;
        double lfo = 0.5 * (1.0 + sin(two_pi * rate_hz * t));
        double mult = 1.0 - depth * lfo;

        for (uint16_t c = 0; c < ch; c++) {
            size_t idx = f * ch + c;
            audio->samples[idx] = (int16_t)(audio->samples[idx] * mult);
        }
    }
    return 0;
}

int wav_overdrive(WavAudio *audio, double drive) {
    if (!audio || !audio->samples || drive < 1.0) return -1;

    double norm = tanh(drive);
    for (size_t i = 0; i < audio->num_samples; i++) {
        double x = audio->samples[i] / 32768.0;
        double shaped = tanh(x * drive) / norm;
        audio->samples[i] = clamp_int16((int32_t)(shaped * 32767.0));
    }
    return 0;
}

int wav_bitcrush(WavAudio *audio, uint8_t target_bits, uint32_t downsample) {
    if (!audio || !audio->samples || target_bits < 1 || target_bits > 16 || downsample == 0) {
        return -1;
    }

    uint16_t ch = audio->format.num_channels;
    if (ch != 1 && ch != 2) return -1;

    int32_t step = 1 << (16 - target_bits);
    size_t total_frames = audio->num_samples / ch;
    int16_t held[2] = {0, 0};

    for (size_t f = 0; f < total_frames; f++) {
        if (f % downsample == 0) {
            for (uint16_t c = 0; c < ch; c++) {
                held[c] = (int16_t)((audio->samples[f * ch + c] / step) * step);
            }
        }
        for (uint16_t c = 0; c < ch; c++) {
            audio->samples[f * ch + c] = held[c];
        }
    }
    return 0;
}

static int apply_reverb(int16_t *samples, size_t frames, uint32_t rate, uint16_t ch, double wet) {
    if (wet <= 0.0) return 0;

    const size_t base_comb[4] = {1310, 1636, 1812, 1927};
    const size_t base_ap[2] = {221, 75};
    double scale = (double)rate / 44100.0;

    size_t c_len[4], a_len[2];
    int16_t *comb[4] = {NULL};
    int16_t *ap[2] = {NULL};

    for (int k = 0; k < 4; k++) {
        c_len[k] = (size_t)(base_comb[k] * scale) + 1;
        comb[k] = calloc(c_len[k], sizeof(int16_t));
        if (!comb[k]) goto fail;
    }
    for (int k = 0; k < 2; k++) {
        a_len[k] = (size_t)(base_ap[k] * scale) + 1;
        ap[k] = calloc(a_len[k], sizeof(int16_t));
        if (!ap[k]) goto fail;
    }

    for (uint16_t c = 0; c < ch; c++) {
        size_t c_idx[4] = {0}, a_idx[2] = {0};
        double lp[4] = {0.0};

        for (int k = 0; k < 4; k++) {
            for (size_t i = 0; i < c_len[k]; i++) comb[k][i] = 0;
        }
        for (int k = 0; k < 2; k++) {
            for (size_t i = 0; i < a_len[k]; i++) ap[k][i] = 0;
        }

        for (size_t f = 0; f < frames; f++) {
            double dry = (double)samples[f * ch + c];
            double sum = 0.0;

            for (int k = 0; k < 4; k++) {
                double delayed = (double)comb[k][c_idx[k]];
                lp[k] = lp[k] * 0.3 + delayed * 0.7;
                comb[k][c_idx[k]] = clamp_int16((int32_t)(dry + lp[k] * 0.84));
                c_idx[k] = (c_idx[k] + 1) % c_len[k];
                sum += delayed;
            }

            double sig = sum * 0.22;
            for (int k = 0; k < 2; k++) {
                double buf_out = (double)ap[k][a_idx[k]];
                ap[k][a_idx[k]] = clamp_int16((int32_t)(sig + buf_out * 0.5));
                sig = buf_out - sig * 0.5;
                a_idx[k] = (a_idx[k] + 1) % a_len[k];
            }

            double out = dry * (1.0 - 0.3 * wet) + sig * wet;
            samples[f * ch + c] = clamp_int16((int32_t)out);
        }
    }

    for (int k = 0; k < 4; k++) free(comb[k]);
    for (int k = 0; k < 2; k++) free(ap[k]);
    return 0;

fail:
    for (int k = 0; k < 4; k++) free(comb[k]);
    for (int k = 0; k < 2; k++) free(ap[k]);
    return -1;
}

int wav_slowed_reverb(WavAudio *audio, double speed, double wet) {
    if (!audio || !audio->samples || speed < 0.25 || speed > 2.0 || wet < 0.0 || wet > 1.0) {
        return -1;
    }

    uint16_t ch = audio->format.num_channels;
    uint32_t rate = audio->format.sample_rate;
    if ((ch != 1 && ch != 2) || rate == 0) return -1;

    size_t old_frames = audio->num_samples / ch;
    size_t new_frames = (size_t)(old_frames / speed);
    if (new_frames == 0) return -1;

    int16_t *resampled = malloc(new_frames * ch * sizeof(int16_t));
    if (!resampled) return -1;

    for (size_t f = 0; f < new_frames; f++) {
        double src_pos = f * speed;
        size_t i0 = (size_t)src_pos;
        size_t i1 = (i0 + 1 < old_frames) ? i0 + 1 : old_frames - 1;
        double frac = src_pos - (double)i0;

        for (uint16_t c = 0; c < ch; c++) {
            double s0 = audio->samples[i0 * ch + c];
            double s1 = audio->samples[i1 * ch + c];
            resampled[f * ch + c] = clamp_int16((int32_t)(s0 + (s1 - s0) * frac));
        }
    }

    free(audio->samples);
    audio->samples = resampled;
    audio->num_samples = new_frames * ch;

    return apply_reverb(audio->samples, new_frames, rate, ch, wet);
}