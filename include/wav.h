#ifndef WAV_H
#define WAV_H

#include <stddef.h>
#include <stdint.h>

#pragma pack(push, 1)
typedef struct {
    uint16_t audio_format;
    uint16_t num_channels;
    uint32_t sample_rate;
    uint32_t byte_rate;
    uint16_t block_align;
    uint16_t bits_per_sample;
} WavFormat;
#pragma pack(pop)

typedef struct {
    char title[128];
    char author[128];
    char description[256];
} WavMetadata;

typedef struct {
    WavFormat format;
    WavMetadata meta;
    int16_t *samples;
    size_t num_samples;
} WavAudio;

int wav_load(const char *path, WavAudio *audio);
int wav_save(const char *path, const WavAudio *audio);
int wav_create(WavAudio *audio, uint32_t sample_rate, uint16_t num_channels, size_t num_samples);
void wav_set_metadata(WavAudio *audio, const char *title, const char *author, const char *description);
void wav_free(WavAudio *audio);
void wav_print_info(const WavAudio *audio);

#endif