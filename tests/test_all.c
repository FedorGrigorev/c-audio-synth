#include "edit.h"
#include "effects.h"
#include "midi.h"
#include "synth.h"
#include "wav.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks_run = 0;
static int checks_failed = 0;

#define CHECK(cond)                                                          \
    do {                                                                     \
        checks_run++;                                                        \
        if (!(cond)) {                                                       \
            fprintf(stderr, "[FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond);\
            checks_failed++;                                                 \
        }                                                                    \
    } while (0)

static int32_t peak_abs(const WavAudio *a) {
    int32_t peak = 0;
    for (size_t i = 0; i < a->num_samples; i++) {
        int32_t v = a->samples[i];
        if (v < 0) v = -v;
        if (v > peak) peak = v;
    }
    return peak;
}

static int write_sample_midi(const char *path) {
    static const uint8_t hdr[14] = {
        'M', 'T', 'h', 'd', 0x00, 0x00, 0x00, 0x06,
        0x00, 0x00,
        0x00, 0x01,
        0x01, 0xE0
    };
    static const uint8_t events[] = {
        0x00, 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20,
        0x00, 0xFF, 0x03, 0x04, 'T', 'e', 's', 't',
        0x00, 0xC0, 0x00,
        0x00, 0x90, 0x3C, 0x64,
        0x00, 0x99, 0x24, 0x6E,
        0x81, 0x70, 0x80, 0x3C, 0x00,
        0x00, 0x89, 0x24, 0x00,
        0x00, 0xFF, 0x2F, 0x00
    };
    uint32_t trk_len = (uint32_t)sizeof(events);
    uint8_t trk_hdr[8] = {
        'M', 'T', 'r', 'k',
        (uint8_t)(trk_len >> 24), (uint8_t)(trk_len >> 16),
        (uint8_t)(trk_len >> 8),  (uint8_t)(trk_len & 0xFFu)
    };

    FILE *f = fopen(path, "wb");
    if (!f) return -1;
    int ok = fwrite(hdr, 1, sizeof(hdr), f) == sizeof(hdr) &&
             fwrite(trk_hdr, 1, sizeof(trk_hdr), f) == sizeof(trk_hdr) &&
             fwrite(events, 1, sizeof(events), f) == sizeof(events);
    return (fclose(f) == 0 && ok) ? 0 : -1;
}

static void test_wav_io_and_meta(void) {
    WavAudio a = {0}, b = {0};
    const char *tmp = "/tmp/wavtool_test_io.wav";

    CHECK(wav_create(&a, 44100, 2, 0) == -1);
    CHECK(wav_create(&a, 44100, 2, 101) == -1);
    CHECK(wav_create(&a, 44100, 3, 300) == -1);
    CHECK(wav_load(NULL, &b) == -1);

    CHECK(wav_create(&a, 44100, 2, 200) == 0);
    CHECK(a.format.audio_format == 1);
    CHECK(a.format.bits_per_sample == 16);
    CHECK(a.format.block_align == 4);
    CHECK(a.format.byte_rate == 176400);
    for (size_t i = 0; i < a.num_samples; i++) {
        a.samples[i] = (int16_t)((i % 2 == 0) ? (int32_t)(i * 100) : -(int32_t)(i * 100));
    }

    wav_set_metadata(&a, "Test", "Fedor", "Hello");
    CHECK(wav_save(tmp, &a) == 0);
    CHECK(wav_load(tmp, &b) == 0);

    CHECK(b.num_samples == a.num_samples);
    CHECK(b.format.sample_rate == 44100 && b.format.num_channels == 2);
    CHECK(memcmp(a.samples, b.samples, a.num_samples * sizeof(int16_t)) == 0);
    CHECK(strcmp(b.meta.title, "Test") == 0);
    CHECK(strcmp(b.meta.author, "Fedor") == 0);
    CHECK(strcmp(b.meta.description, "Hello") == 0);

    remove(tmp);
    wav_free(&a);
    wav_free(&b);
}

static void test_edit_trim_merge_mix(void) {
    WavAudio a = {0}, b = {0}, out = {0};

    CHECK(wav_create(&a, 1000, 2, 2000) == 0);
    for (size_t f = 0; f < 1000; f++) {
        a.samples[f * 2] = (int16_t)(f + 1);
        a.samples[f * 2 + 1] = (int16_t)-(int32_t)(f + 1);
    }
    CHECK(wav_trim(&a, -1.0, 0.5) == -1);
    CHECK(wav_trim(&a, 0.5, 0.5) == -1);
    CHECK(wav_trim(&a, 2.0, 3.0) == -1);
    CHECK(wav_trim(&a, 0.25, 0.75) == 0);
    CHECK(a.num_samples == 1000);
    CHECK(a.samples[0] == 251 && a.samples[1] == -251);
    CHECK(a.samples[998] == 750 && a.samples[999] == -750);
    CHECK(wav_trim(&a, 0.25, 5.0) == 0);
    CHECK(a.num_samples == 500);
    wav_free(&a);

    CHECK(wav_create(&a, 1000, 1, 10) == 0);
    CHECK(wav_create(&b, 1000, 1, 15) == 0);
    for (size_t i = 0; i < 10; i++) a.samples[i] = (int16_t)(i + 1);
    for (size_t i = 0; i < 15; i++) b.samples[i] = (int16_t)(i + 100);
    wav_set_metadata(&a, "First", NULL, NULL);

    CHECK(wav_merge(&a, &a, &b) == -1);
    CHECK(wav_merge(&out, &a, &b) == 0);
    CHECK(out.num_samples == 25);
    CHECK(out.samples[0] == 1 && out.samples[9] == 10);
    CHECK(out.samples[10] == 100 && out.samples[24] == 114);
    CHECK(strcmp(out.meta.title, "First") == 0);
    wav_free(&out);
    wav_free(&b);

    CHECK(wav_create(&b, 2000, 1, 15) == 0);
    CHECK(wav_merge(&out, &a, &b) == -1);
    wav_free(&b);
    CHECK(wav_create(&b, 1000, 2, 20) == 0);
    CHECK(wav_merge(&out, &a, &b) == -1);
    wav_free(&a);
    wav_free(&b);

    CHECK(wav_create(&a, 100, 1, 100) == 0);
    CHECK(wav_create(&b, 100, 1, 100) == 0);
    for (size_t i = 0; i < 100; i++) {
        a.samples[i] = 10000;
        b.samples[i] = 20000;
    }

    CHECK(wav_mix(&a, &a, &b, 0.5) == -1);
    CHECK(wav_mix(&out, &a, &b, -1.0) == -1);
    CHECK(wav_mix(&out, &a, &b, 0.5) == 0);
    CHECK(out.num_samples == 150);
    CHECK(out.samples[0] == 10000);
    CHECK(out.samples[149] == 20000);
    CHECK(out.samples[60] < out.samples[75] && out.samples[75] < out.samples[90]);
    wav_free(&out);

    CHECK(wav_mix(&out, &a, &b, 0.0) == 0);
    CHECK(out.num_samples == 200);
    wav_free(&out);

    CHECK(wav_mix(&out, &a, &b, 5.0) == 0);
    CHECK(out.num_samples == 100);
    wav_free(&out);
    wav_free(&a);
    wav_free(&b);

    CHECK(wav_create(&a, 1000, 1, 1000) == 0);
    CHECK(wav_create(&b, 2000, 2, 4000) == 0);
    CHECK(wav_mix(&out, &a, &b, 0.5) == 0);
    CHECK(out.format.sample_rate == 1000 && out.format.num_channels == 2);
    CHECK(out.num_samples == 3000);
    wav_free(&out);
    wav_free(&a);
    wav_free(&b);
}

static void test_effects(void) {
    WavAudio a = {0};

    CHECK(wav_create(&a, 1000, 1, 4) == 0);
    a.samples[0] = 1000;
    a.samples[1] = -1000;
    a.samples[2] = 25000;
    a.samples[3] = -25000;
    CHECK(wav_volume(&a, 2.0) == 0);
    CHECK(a.samples[0] == 2000 && a.samples[1] == -2000);
    CHECK(a.samples[2] == 32767 && a.samples[3] <= -32767);
    wav_free(&a);

    CHECK(wav_create(&a, 1000, 1, 4) == 0);
    a.samples[0] = 10; a.samples[1] = 20; a.samples[2] = 30; a.samples[3] = 40;
    CHECK(wav_reverse(&a) == 0);
    CHECK(a.samples[0] == 40 && a.samples[1] == 30 && a.samples[2] == 20 && a.samples[3] == 10);
    wav_free(&a);

    CHECK(wav_create(&a, 1000, 1, 1000) == 0);
    for (size_t i = 0; i < a.num_samples; i++) a.samples[i] = 10000;
    CHECK(wav_fade(&a, 0.25, 0.25) == 0);
    CHECK(abs(a.samples[0]) < 100 && abs(a.samples[999]) < 100);
    CHECK(a.samples[500] == 10000);
    wav_free(&a);

    CHECK(wav_create(&a, 1000, 1, 500) == 0);
    a.samples[0] = 20000;
    CHECK(wav_echo(&a, 100, 0.5) == 0);
    CHECK(a.samples[0] == 20000);
    CHECK(a.samples[100] >= 9999 && a.samples[100] <= 10001);
    wav_free(&a);

    CHECK(wav_create(&a, 1000, 1, 1000) == 0);
    for (size_t i = 0; i < a.num_samples; i++) a.samples[i] = 10000;
    CHECK(wav_tremolo(&a, 5.0, 0.5) == 0);
    CHECK(peak_abs(&a) > 0);
    wav_free(&a);

    CHECK(wav_create(&a, 1000, 1, 100) == 0);
    for (size_t i = 0; i < a.num_samples; i++) a.samples[i] = 5000;
    CHECK(wav_overdrive(&a, 4.0) == 0);
    CHECK(peak_abs(&a) > 5000);
    wav_free(&a);

    CHECK(wav_create(&a, 1000, 1, 100) == 0);
    for (size_t i = 0; i < a.num_samples; i++) a.samples[i] = (int16_t)(i * 200);
    CHECK(wav_bitcrush(&a, 6, 4) == 0);
    CHECK(a.samples[0] == a.samples[1] && a.samples[1] == a.samples[2] && a.samples[2] == a.samples[3]);
    wav_free(&a);

    CHECK(wav_synth_generate(&a, WAVE_SINE, 440.0, 0.1, 4000) == 0);
    size_t before = a.num_samples;
    CHECK(wav_slowed_reverb(&a, 0.5, 0.4) == 0);
    CHECK(a.num_samples > before);
    wav_free(&a);
}

static void test_synth(void) {
    WavAudio a = {0};

    CHECK(wav_synth_generate(&a, WAVE_SINE, 0.0, 0.1, 44100) == -1);
    CHECK(wav_synth_generate(&a, WAVE_SINE, 440.0, 0.0, 44100) == -1);
    CHECK(wav_synth_generate(&a, WAVE_SINE, 440.0, 0.1, 0) == -1);

    for (int w = WAVE_SINE; w <= WAVE_FM; w++) {
        WaveType wt = (WaveType)w;
        CHECK(strcmp(synth_wave_name(wt), "Unknown") != 0);
        CHECK(wav_synth_generate(&a, wt, 440.0, 0.1, 44100) == 0);
        CHECK(a.num_samples == 4410 && a.format.num_channels == 1 && a.format.sample_rate == 44100);
        CHECK(peak_abs(&a) > 1000);
        wav_free(&a);
    }
}

static void test_midi(void) {
    const char *tmp = "/tmp/wavtool_test.mid";
    WavAudio a = {0};

    CHECK(midi_render("/tmp/does_not_exist_wavtool.mid", &a, 44100, WAVE_PLUCK, 1) == -1);
    CHECK(write_sample_midi(tmp) == 0);

    CHECK(midi_render(tmp, &a, 44100, WAVE_PLUCK, 1) == 0);
    CHECK(a.format.num_channels == 2 && a.format.sample_rate == 44100 && a.num_samples > 0);
    CHECK(strcmp(a.meta.title, "Test") == 0);
    CHECK(peak_abs(&a) > 1000);
    wav_free(&a);

    CHECK(midi_render(tmp, &a, 22050, WAVE_SAW, 0) == 0);
    CHECK(a.format.num_channels == 2 && a.format.sample_rate == 22050 && a.num_samples > 0);
    CHECK(peak_abs(&a) > 1000);
    wav_free(&a);

    remove(tmp);
}

int main(void) {
    test_wav_io_and_meta();
    test_edit_trim_merge_mix();
    test_effects();
    test_synth();
    test_midi();

    printf("Passed %d / %d checks.\n", checks_run - checks_failed, checks_run);
    return checks_failed == 0 ? 0 : 1;
}
