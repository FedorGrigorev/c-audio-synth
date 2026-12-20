#include "edit.h"
#include "effects.h"
#include <stdlib.h>
#include <string.h>

static double sample_at(const WavAudio *src, size_t src_frames, double src_pos, uint16_t ch_idx) {
    if (src_pos < 0.0 || src_pos >= (double)src_frames) return 0.0;
    size_t i0 = (size_t)src_pos;
    size_t i1 = (i0 + 1 < src_frames) ? i0 + 1 : src_frames - 1;
    double frac = src_pos - (double)i0;
    uint16_t ch = src->format.num_channels;
    uint16_t c = (ch == 1) ? 0 : ch_idx;
    double s0 = (double)src->samples[i0 * ch + c];
    double s1 = (double)src->samples[i1 * ch + c];
    return s0 + (s1 - s0) * frac;
}

int wav_trim(WavAudio *audio, double start_sec, double end_sec) {
    if (!audio || !audio->samples || start_sec < 0.0 || end_sec <= start_sec) {
        return -1;
    }

    uint16_t ch = audio->format.num_channels;
    uint32_t rate = audio->format.sample_rate;
    if ((ch != 1 && ch != 2) || rate == 0) {
        return -1;
    }

    size_t total_frames = audio->num_samples / ch;
    size_t start_frame = (size_t)(start_sec * rate);
    size_t end_frame = (size_t)(end_sec * rate);
    if (end_frame > total_frames) end_frame = total_frames;
    if (start_frame >= end_frame) return -1;

    size_t new_samples = (end_frame - start_frame) * ch;
    int16_t *trimmed = malloc(new_samples * sizeof(int16_t));
    if (!trimmed) return -1;

    memcpy(trimmed, audio->samples + start_frame * ch, new_samples * sizeof(int16_t));
    free(audio->samples);
    audio->samples = trimmed;
    audio->num_samples = new_samples;
    return 0;
}

int wav_merge(WavAudio *dst, const WavAudio *a, const WavAudio *b) {
    if (!dst || !a || !b || dst == a || dst == b ||
        !a->samples || !b->samples || a->num_samples == 0 || b->num_samples == 0) {
        return -1;
    }

    if (a->format.sample_rate != b->format.sample_rate ||
        a->format.num_channels != b->format.num_channels ||
        a->format.bits_per_sample != b->format.bits_per_sample) {
        return -1;
    }

    size_t total_samples = a->num_samples + b->num_samples;
    if (wav_create(dst, a->format.sample_rate, a->format.num_channels, total_samples) != 0) {
        return -1;
    }

    dst->meta = a->meta;
    memcpy(dst->samples, a->samples, a->num_samples * sizeof(int16_t));
    memcpy(dst->samples + a->num_samples, b->samples, b->num_samples * sizeof(int16_t));
    return 0;
}

int wav_mix(WavAudio *dst, const WavAudio *a, const WavAudio *b, double crossfade_sec) {
    if (!dst || !a || !b || dst == a || dst == b ||
        !a->samples || !b->samples || a->num_samples == 0 || b->num_samples == 0 ||
        !(crossfade_sec >= 0.0)) {
        return -1;
    }

    uint16_t ca = a->format.num_channels, cb = b->format.num_channels;
    uint32_t ra = a->format.sample_rate, rb = b->format.sample_rate;
    if ((ca != 1 && ca != 2) || (cb != 1 && cb != 2) || ra == 0 || rb == 0) return -1;

    uint32_t out_rate = ra;
    uint16_t out_ch = (ca == 2 || cb == 2) ? 2 : 1;

    size_t a_frames = a->num_samples / ca;
    size_t b_src_frames = b->num_samples / cb;
    size_t b_out_frames = (size_t)((double)b_src_frames * (double)out_rate / (double)rb);
    if (b_out_frames == 0) return -1;

    size_t overlap = (size_t)(crossfade_sec * (double)out_rate);
    if (overlap > a_frames) overlap = a_frames;
    if (overlap > b_out_frames) overlap = b_out_frames;

    size_t b_start = a_frames - overlap;
    size_t total_frames = b_start + b_out_frames;

    if (wav_create(dst, out_rate, out_ch, total_frames * out_ch) != 0) {
        return -1;
    }

    dst->meta = a->meta;
    double speed_b = (double)rb / (double)out_rate;

    for (size_t f = 0; f < total_frames; f++) {
        double ga = 1.0, gb = 1.0;
        if (overlap > 0 && f >= b_start && f < a_frames) {
            double t = (overlap > 1) ? (double)(f - b_start) / (double)(overlap - 1) : 0.5;
            ga = 1.0 - t;
            gb = t;
        }

        for (uint16_t c = 0; c < out_ch; c++) {
            double sum = 0.0;
            if (f < a_frames) {
                uint16_t ac = (ca == 1) ? 0 : c;
                sum += (double)a->samples[f * ca + ac] * ga;
            }
            if (f >= b_start) {
                sum += sample_at(b, b_src_frames, (double)(f - b_start) * speed_b, c) * gb;
            }
            dst->samples[f * out_ch + c] = clamp_int16((int32_t)sum);
        }
    }

    return 0;
}
