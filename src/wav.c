#include "wav.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#pragma pack(push, 1)
typedef struct {
    char id[4];
    uint32_t size;
} Chunk;
#pragma pack(pop)

static uint32_t tag_bytes(const char *s) {
    if (!s || !s[0]) return 0;
    uint32_t len = (uint32_t)strlen(s) + 1;
    return 8 + len + (len % 2);
}

static void write_tag(FILE *f, const char *id, const char *s) {
    if (!s || !s[0]) return;
    uint32_t len = (uint32_t)strlen(s) + 1;
    Chunk c;
    memcpy(c.id, id, 4);
    c.size = len;
    fwrite(&c, sizeof(Chunk), 1, f);
    fwrite(s, 1, len, f);
    if (len % 2) fputc(0, f);
}

static void read_list(FILE *f, uint32_t size, WavMetadata *m) {
    char type[4];
    if (size < 4 || fread(type, 1, 4, f) != 4 || memcmp(type, "INFO", 4) != 0) {
        fseek(f, (long)((size >= 4 ? size - 4 : size) + (size % 2)), SEEK_CUR);
        return;
    }
    uint32_t left = size - 4;
    while (left >= sizeof(Chunk)) {
        Chunk sub;
        if (fread(&sub, sizeof(Chunk), 1, f) != 1) break;
        uint32_t pad = sub.size + (sub.size % 2);
        left -= sizeof(Chunk);
        if (pad > left) {
            fseek(f, (long)left, SEEK_CUR);
            break;
        }
        char *dst = NULL;
        size_t cap = 0;
        if (memcmp(sub.id, "INAM", 4) == 0) { dst = m->title; cap = sizeof(m->title); }
        else if (memcmp(sub.id, "IART", 4) == 0) { dst = m->author; cap = sizeof(m->author); }
        else if (memcmp(sub.id, "ICMT", 4) == 0) { dst = m->description; cap = sizeof(m->description); }

        if (dst) {
            size_t n = sub.size < cap - 1 ? sub.size : cap - 1;
            if (fread(dst, 1, n, f) != n) n = 0;
            dst[n] = '\0';
            if (pad > n) fseek(f, (long)(pad - n), SEEK_CUR);
        } else {
            fseek(f, (long)pad, SEEK_CUR);
        }
        left -= pad;
    }
    if (left > 0) fseek(f, (long)left, SEEK_CUR);
    if (size % 2) fseek(f, 1, SEEK_CUR);
}

void wav_set_metadata(WavAudio *audio, const char *title, const char *author, const char *description) {
    if (!audio) return;
    if (title) snprintf(audio->meta.title, sizeof(audio->meta.title), "%s", title);
    if (author) snprintf(audio->meta.author, sizeof(audio->meta.author), "%s", author);
    if (description) snprintf(audio->meta.description, sizeof(audio->meta.description), "%s", description);
}

static int wav_load_pcm(const char *path, WavAudio *audio) {
    memset(audio, 0, sizeof(WavAudio));
    FILE *f = fopen(path, "rb");
    if (!f) return -1;

    Chunk riff;
    char wave[4];
    if (fread(&riff, sizeof(Chunk), 1, f) != 1 || fread(wave, 1, 4, f) != 4 ||
        memcmp(riff.id, "RIFF", 4) != 0 || memcmp(wave, "WAVE", 4) != 0) {
        fclose(f);
        return -1;
    }

    int has_fmt = 0, has_data = 0;
    Chunk c;
    while (fread(&c, sizeof(Chunk), 1, f) == 1) {
        uint32_t pad = c.size + (c.size % 2);
        if (memcmp(c.id, "fmt ", 4) == 0 && c.size >= sizeof(WavFormat)) {
            if (fread(&audio->format, sizeof(WavFormat), 1, f) != 1) { fclose(f); return -1; }
            if (pad > sizeof(WavFormat)) fseek(f, (long)(pad - sizeof(WavFormat)), SEEK_CUR);
            has_fmt = 1;
        } else if (memcmp(c.id, "LIST", 4) == 0) {
            read_list(f, c.size, &audio->meta);
        } else if (memcmp(c.id, "data", 4) == 0 && c.size > 0) {
            audio->num_samples = c.size / sizeof(int16_t);
            audio->samples = malloc(c.size);
            if (!audio->samples || fread(audio->samples, 1, c.size, f) != c.size) {
                wav_free(audio);
                fclose(f);
                return -1;
            }
            if (c.size % 2) fseek(f, 1, SEEK_CUR);
            has_data = 1;
        } else {
            fseek(f, (long)pad, SEEK_CUR);
        }
    }
    fclose(f);

    if (!has_fmt || !has_data || audio->format.audio_format != 1 || audio->format.bits_per_sample != 16) {
        wav_free(audio);
        return -1;
    }
    return 0;
}

static int decode_to_temp_wav(const char *src_path, const char *tmp_path) {
    if (strchr(src_path, '\'')) return -1;
    char cmd[1024];
    int n = snprintf(cmd, sizeof(cmd),
                     "ffmpeg -v error -y -i '%s' -acodec pcm_s16le '%s'",
                     src_path, tmp_path);
    return (n > 0 && (size_t)n < sizeof(cmd) && system(cmd) == 0) ? 0 : -1;
}

int wav_load(const char *path, WavAudio *audio) {
    if (!path || !audio) return -1;
    if (wav_load_pcm(path, audio) == 0) return 0;

    const char *tmp_wav = "/tmp/wavtool_decoded.wav";
    if (decode_to_temp_wav(path, tmp_wav) != 0) return -1;

    int status = wav_load_pcm(tmp_wav, audio);
    remove(tmp_wav);
    return status;
}

int wav_save(const char *path, const WavAudio *audio) {
    if (!path || !audio || !audio->samples || audio->num_samples == 0) return -1;
    FILE *f = fopen(path, "wb");
    if (!f) return -1;

    uint32_t data_sz = (uint32_t)(audio->num_samples * sizeof(int16_t));
    uint32_t list_sz = 4 + tag_bytes(audio->meta.title) + tag_bytes(audio->meta.author) + tag_bytes(audio->meta.description);
    uint32_t total = 4 + 8 + sizeof(WavFormat) + 8 + data_sz + (list_sz > 4 ? 8 + list_sz : 0);

    Chunk riff = {{'R', 'I', 'F', 'F'}, total};
    fwrite(&riff, sizeof(Chunk), 1, f);
    fwrite("WAVE", 1, 4, f);

    Chunk fmt_c = {{'f', 'm', 't', ' '}, sizeof(WavFormat)};
    fwrite(&fmt_c, sizeof(Chunk), 1, f);
    fwrite(&audio->format, sizeof(WavFormat), 1, f);

    if (list_sz > 4) {
        Chunk list_c = {{'L', 'I', 'S', 'T'}, list_sz};
        fwrite(&list_c, sizeof(Chunk), 1, f);
        fwrite("INFO", 1, 4, f);
        write_tag(f, "INAM", audio->meta.title);
        write_tag(f, "IART", audio->meta.author);
        write_tag(f, "ICMT", audio->meta.description);
    }

    Chunk data_c = {{'d', 'a', 't', 'a'}, data_sz};
    fwrite(&data_c, sizeof(Chunk), 1, f);
    fwrite(audio->samples, 1, data_sz, f);

    return fclose(f) == 0 ? 0 : -1;
}

int wav_create(WavAudio *audio, uint32_t sample_rate, uint16_t num_channels, size_t num_samples) {
    if (!audio || sample_rate == 0 || (num_channels != 1 && num_channels != 2) ||
        num_samples == 0 || num_samples % num_channels != 0) return -1;

    memset(audio, 0, sizeof(WavAudio));
    audio->samples = calloc(num_samples, sizeof(int16_t));
    if (!audio->samples) return -1;

    audio->format.audio_format = 1;
    audio->format.num_channels = num_channels;
    audio->format.sample_rate = sample_rate;
    audio->format.bits_per_sample = 16;
    audio->format.block_align = num_channels * sizeof(int16_t);
    audio->format.byte_rate = sample_rate * audio->format.block_align;
    audio->num_samples = num_samples;
    return 0;
}

void wav_free(WavAudio *audio) {
    if (!audio) return;
    free(audio->samples);
    audio->samples = NULL;
    audio->num_samples = 0;
}

void wav_print_info(const WavAudio *audio) {
    if (!audio) return;
    double dur = (audio->format.sample_rate && audio->format.num_channels)
        ? (double)audio->num_samples / (audio->format.sample_rate * audio->format.num_channels) : 0.0;

    printf("Format: PCM %u-bit, %u ch, %u Hz\n",
           audio->format.bits_per_sample, audio->format.num_channels, audio->format.sample_rate);
    printf("Samples: %zu (%.2f sec)\n", audio->num_samples, dur);
    if (audio->meta.title[0]) printf("Title: %s\n", audio->meta.title);
    if (audio->meta.author[0]) printf("Author: %s\n", audio->meta.author);
    if (audio->meta.description[0]) printf("Description: %s\n", audio->meta.description);
}