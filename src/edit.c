#include "edit.h"
#include <stdlib.h>
#include <string.h>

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
    if (end_frame > total_frames) {
        end_frame = total_frames;
    }
    if (start_frame >= end_frame) {
        return -1;
    }

    size_t new_frames = end_frame - start_frame;
    size_t new_samples = new_frames * ch;
    int16_t *trimmed = malloc(new_samples * sizeof(int16_t));
    if (!trimmed) {
        return -1;
    }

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