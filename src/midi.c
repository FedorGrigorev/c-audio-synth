#include "midi.h"
#include "effects.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const double TWO_PI = 6.28318530717958647692;
static const double HALF_PI = 1.57079632679489661923;
static const double MAX_RENDER_SEC = 600.0;

typedef struct {
    uint64_t tick;
    uint32_t us_per_qn;
    size_t order;
} TempoEvent;

typedef struct {
    uint64_t start_tick;
    uint64_t end_tick;
    uint8_t channel;
    uint8_t note;
    uint8_t velocity;
    uint8_t program;
} MidiNote;

typedef struct {
    MidiNote *notes;
    size_t n_notes, cap_notes;
    TempoEvent *tempos;
    size_t n_tempos, cap_tempos;
    char title[128];
} MidiData;

static uint16_t read_u16_be(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t read_u24_be(const uint8_t *p) {
    return ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
}

static uint32_t read_u32_be(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static int read_vlq(const uint8_t *buf, size_t end, size_t *pos, uint32_t *out) {
    uint32_t val = 0;
    for (int i = 0; i < 4; i++) {
        if (*pos >= end) return -1;
        uint8_t b = buf[(*pos)++];
        val = (val << 7) | (b & 0x7Fu);
        if ((b & 0x80u) == 0) {
            *out = val;
            return 0;
        }
    }
    return -1;
}

static int push_note(MidiData *md, MidiNote n) {
    if (md->n_notes == md->cap_notes) {
        size_t ncap = md->cap_notes ? md->cap_notes * 2 : 256;
        MidiNote *tmp = realloc(md->notes, ncap * sizeof(MidiNote));
        if (!tmp) return -1;
        md->notes = tmp;
        md->cap_notes = ncap;
    }
    md->notes[md->n_notes++] = n;
    return 0;
}

static int push_tempo(MidiData *md, uint64_t tick, uint32_t us_per_qn) {
    if (md->n_tempos == md->cap_tempos) {
        size_t ncap = md->cap_tempos ? md->cap_tempos * 2 : 16;
        TempoEvent *tmp = realloc(md->tempos, ncap * sizeof(TempoEvent));
        if (!tmp) return -1;
        md->tempos = tmp;
        md->cap_tempos = ncap;
    }
    md->tempos[md->n_tempos].tick = tick;
    md->tempos[md->n_tempos].us_per_qn = us_per_qn;
    md->tempos[md->n_tempos].order = md->n_tempos;
    md->n_tempos++;
    return 0;
}

static void close_note(int active[16][128], MidiData *md, uint8_t ch, uint8_t note, uint64_t tick) {
    int idx = active[ch][note];
    if (idx >= 0) {
        md->notes[idx].end_tick = (tick > md->notes[idx].start_tick) ? tick : md->notes[idx].start_tick + 1;
        active[ch][note] = -1;
    }
}

static int cmp_tempo(const void *pa, const void *pb) {
    const TempoEvent *a = (const TempoEvent *)pa;
    const TempoEvent *b = (const TempoEvent *)pb;
    if (a->tick != b->tick) return (a->tick < b->tick) ? -1 : 1;
    if (a->order != b->order) return (a->order < b->order) ? -1 : 1;
    return 0;
}

static double ticks_to_sec(uint64_t tick, const MidiData *md, int smpte, uint16_t ppqn, double smpte_tick_sec) {
    if (smpte) return (double)tick * smpte_tick_sec;

    double sec = 0.0;
    uint64_t cur_tick = 0;
    uint32_t cur_us = 500000u;

    for (size_t i = 0; i < md->n_tempos; i++) {
        if (md->tempos[i].tick > tick) break;
        if (md->tempos[i].tick > cur_tick) {
            sec += (double)(md->tempos[i].tick - cur_tick) * ((double)cur_us / 1000000.0) / (double)ppqn;
            cur_tick = md->tempos[i].tick;
        }
        cur_us = md->tempos[i].us_per_qn;
    }
    sec += (double)(tick - cur_tick) * ((double)cur_us / 1000000.0) / (double)ppqn;
    return sec;
}

static WaveType program_to_wave(uint8_t prog) {
    if (prog <= 7)   return WAVE_PLUCK;
    if (prog <= 23)  return WAVE_FM;
    if (prog <= 31)  return WAVE_PLUCK;
    if (prog <= 39)  return WAVE_SAW;
    if (prog <= 55)  return WAVE_SAW;
    if (prog <= 79)  return WAVE_TRIANGLE;
    if (prog <= 95)  return WAVE_SQUARE;
    return WAVE_PLUCK;
}

static void render_drum(float *mix, size_t total_frames, uint32_t rate, size_t start_frame,
                        uint8_t note, double amp, uint32_t *rng) {
    double max_dur = 0.25;
    if (note == 42 || note == 44) max_dur = 0.12;
    else if (note == 46 || note == 49 || note == 51 || note == 52 || note == 55 || note == 57) max_dur = 0.45;

    size_t len = (size_t)(max_dur * rate);
    if (start_frame >= total_frames) return;
    if (start_frame + len > total_frames) len = total_frames - start_frame;

    double phase = 0.0;
    double prev_n = 0.0;
    double base_f = 440.0 * pow(2.0, ((double)note - 69.0) / 12.0);

    for (size_t i = 0; i < len; i++) {
        double t = (double)i / (double)rate;
        double s = 0.0;
        if (note == 35 || note == 36) {
            double f = 130.0 * exp(-22.0 * t) + 42.0;
            phase += f / (double)rate;
            if (phase >= 1.0) phase -= floor(phase);
            s = sin(TWO_PI * phase) * exp(-14.0 * t) * 1.1;
        } else if (note == 38 || note == 40 || note == 39) {
            double n = synth_sample(WAVE_NOISE, 0.0, t, rng);
            s = n * exp(-20.0 * t) * 0.7 + sin(TWO_PI * 185.0 * t) * exp(-32.0 * t) * 0.5;
        } else if (note == 42 || note == 44) {
            double n = synth_sample(WAVE_NOISE, 0.0, t, rng);
            s = (n - prev_n) * exp(-45.0 * t) * 0.42;
            prev_n = n;
        } else if (note == 46 || note == 49 || note == 51 || note == 52 || note == 55 || note == 57) {
            double n = synth_sample(WAVE_NOISE, 0.0, t, rng);
            s = (n - prev_n) * exp(-8.0 * t) * 0.34;
            prev_n = n;
        } else {
            double f = base_f * (1.25 * exp(-18.0 * t) + 0.55);
            phase += f / (double)rate;
            if (phase >= 1.0) phase -= floor(phase);
            s = sin(TWO_PI * phase) * exp(-16.0 * t) * 0.55;
        }

        float v = (float)(s * amp * 0.75);
        size_t idx = (start_frame + i) * 2;
        mix[idx] += v;
        mix[idx + 1] += v;
    }
}

static void parse_track(const uint8_t *buf, size_t start, size_t end, MidiData *md) {
    int active[16][128];
    uint8_t ch_prog[16] = {0};
    for (int c = 0; c < 16; c++) {
        for (int n = 0; n < 128; n++) active[c][n] = -1;
    }

    size_t pos = start;
    uint64_t abs_tick = 0;
    uint8_t running = 0;

    while (pos < end) {
        uint32_t delta = 0;
        if (read_vlq(buf, end, &pos, &delta) != 0 || pos >= end) break;
        abs_tick += delta;

        uint8_t b = buf[pos];
        if (b == 0xFF) {
            pos++;
            running = 0;
            if (pos >= end) break;
            uint8_t mtype = buf[pos++];
            uint32_t mlen = 0;
            if (read_vlq(buf, end, &pos, &mlen) != 0) break;
            if (mlen > end - pos) mlen = (uint32_t)(end - pos);

            if (mtype == 0x51 && mlen == 3) {
                uint32_t us = read_u24_be(buf + pos);
                if (us > 0) push_tempo(md, abs_tick, us);
            } else if (mtype == 0x03 && mlen > 0 && md->title[0] == '\0') {
                size_t n = mlen < sizeof(md->title) - 1 ? mlen : sizeof(md->title) - 1;
                for (size_t i = 0; i < n; i++) {
                    uint8_t ch = buf[pos + i];
                    md->title[i] = (ch >= 32 && ch <= 126) ? (char)ch : ' ';
                }
                md->title[n] = '\0';
            } else if (mtype == 0x2F) {
                break;
            }
            pos += mlen;
        } else if (b == 0xF0 || b == 0xF7) {
            pos++;
            running = 0;
            uint32_t slen = 0;
            if (read_vlq(buf, end, &pos, &slen) != 0) break;
            if (slen > end - pos) slen = (uint32_t)(end - pos);
            pos += slen;
        } else {
            uint8_t status = 0;
            if (b & 0x80u) {
                status = b;
                pos++;
                running = status;
            } else {
                if (running == 0) break;
                status = running;
            }

            uint8_t type = status & 0xF0u;
            uint8_t ch = status & 0x0Fu;
            size_t need = (type == 0xC0 || type == 0xD0) ? 1 : 2;
            if (type < 0x80 || type >= 0xF0 || need > end - pos) break;

            uint8_t d0 = buf[pos++];
            uint8_t d1 = (need == 2) ? buf[pos++] : 0;

            if (type == 0x90 && (d1 & 0x7Fu) > 0) {
                uint8_t note = d0 & 0x7Fu;
                close_note(active, md, ch, note, abs_tick);
                MidiNote mn = {abs_tick, abs_tick + 1, ch, note, d1 & 0x7Fu, ch_prog[ch]};
                if (push_note(md, mn) == 0) active[ch][note] = (int)(md->n_notes - 1);
            } else if (type == 0x80 || (type == 0x90 && (d1 & 0x7Fu) == 0)) {
                close_note(active, md, ch, d0 & 0x7Fu, abs_tick);
            } else if (type == 0xC0) {
                ch_prog[ch] = d0 & 0x7Fu;
            } else if (type == 0xB0 && (d0 == 120 || d0 == 123)) {
                for (int n = 0; n < 128; n++) close_note(active, md, ch, (uint8_t)n, abs_tick);
            }
        }
    }

    for (int c = 0; c < 16; c++) {
        for (int n = 0; n < 128; n++) close_note(active, md, (uint8_t)c, (uint8_t)n, abs_tick);
    }
}

int midi_render(const char *path, WavAudio *audio, uint32_t sample_rate, WaveType voice, int auto_gm) {
    if (!path || !audio || sample_rate == 0) return -1;

    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return -1; }
    long flen = ftell(f);
    if (flen < 14 || flen > 32 * 1024 * 1024 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return -1; }

    size_t file_sz = (size_t)flen;
    uint8_t *buf = malloc(file_sz);
    if (!buf || fread(buf, 1, file_sz, f) != file_sz) {
        free(buf);
        fclose(f);
        return -1;
    }
    fclose(f);

    if (memcmp(buf, "MThd", 4) != 0) { free(buf); return -1; }
    uint32_t hdr_len = read_u32_be(buf + 4);
    if (hdr_len < 6 || 8 + hdr_len > file_sz) { free(buf); return -1; }

    uint16_t format = read_u16_be(buf + 8);
    uint16_t ntracks = read_u16_be(buf + 10);
    uint16_t division = read_u16_be(buf + 12);
    if (format > 1 || ntracks == 0) { free(buf); return -1; }

    int smpte = (division & 0x8000u) != 0;
    uint16_t ppqn = smpte ? 0 : (division & 0x7FFFu);
    double smpte_tick_sec = 0.0;
    if (smpte) {
        int raw_fps = -(int8_t)(division >> 8);
        double fps = (raw_fps == 29) ? 29.97 : (double)raw_fps;
        uint32_t tpf = division & 0xFFu;
        if (fps <= 0.0 || tpf == 0) { free(buf); return -1; }
        smpte_tick_sec = 1.0 / (fps * (double)tpf);
    } else if (ppqn == 0) {
        free(buf);
        return -1;
    }

    MidiData md = {0};
    size_t pos = 8 + hdr_len;
    uint16_t parsed = 0;

    while (parsed < ntracks && file_sz - pos >= 8) {
        const uint8_t *id = buf + pos;
        uint32_t clen = read_u32_be(buf + pos + 4);
        pos += 8;
        if (clen > file_sz - pos) break;
        if (memcmp(id, "MTrk", 4) == 0) {
            parse_track(buf, pos, pos + clen, &md);
            parsed++;
        }
        pos += clen;
    }
    free(buf);

    if (md.n_notes == 0) {
        free(md.notes);
        free(md.tempos);
        return -1;
    }
    if (md.n_tempos > 1) qsort(md.tempos, md.n_tempos, sizeof(TempoEvent), cmp_tempo);

    double max_end = 0.0;
    for (size_t i = 0; i < md.n_notes; i++) {
        double s = ticks_to_sec(md.notes[i].start_tick, &md, smpte, ppqn, smpte_tick_sec);
        double e = ticks_to_sec(md.notes[i].end_tick, &md, smpte, ppqn, smpte_tick_sec);
        if (s >= MAX_RENDER_SEC) continue;
        if (e > MAX_RENDER_SEC) e = MAX_RENDER_SEC;
        if (e > max_end) max_end = e;
    }

    if (max_end <= 0.0) {
        free(md.notes);
        free(md.tempos);
        return -1;
    }

    size_t total_frames = (size_t)((max_end + 0.4) * sample_rate) + 1;
    float *mix = calloc(total_frames * 2, sizeof(float));
    if (!mix) {
        free(md.notes);
        free(md.tempos);
        return -1;
    }

    uint32_t rng = 0x5A17BEEFu;
    for (size_t i = 0; i < md.n_notes; i++) {
        const MidiNote *mn = &md.notes[i];
        double s_sec = ticks_to_sec(mn->start_tick, &md, smpte, ppqn, smpte_tick_sec);
        double e_sec = ticks_to_sec(mn->end_tick, &md, smpte, ppqn, smpte_tick_sec);
        if (s_sec >= MAX_RENDER_SEC) continue;
        if (e_sec > MAX_RENDER_SEC) e_sec = MAX_RENDER_SEC;

        size_t start_f = (size_t)(s_sec * sample_rate);
        double amp = (double)mn->velocity / 127.0;

        if (mn->channel == 9) {
            render_drum(mix, total_frames, sample_rate, start_f, mn->note, amp, &rng);
            continue;
        }

        WaveType wt = auto_gm ? program_to_wave(mn->program) : voice;
        double dur = e_sec - s_sec;
        double att = 0.008;
        double rel = (wt == WAVE_PLUCK || wt == WAVE_FM) ? 0.14 : 0.06;
        double total_dur = dur + rel;
        size_t len = (size_t)(total_dur * sample_rate);
        if (start_f >= total_frames || len == 0) continue;
        if (start_f + len > total_frames) len = total_frames - start_f;

        double freq = 440.0 * pow(2.0, ((double)mn->note - 69.0) / 12.0);
        double step = freq / (double)sample_rate;
        double pan = ((double)(mn->channel % 5) - 2.0) * 0.22;
        double angle = (pan + 1.0) * 0.5 * HALF_PI;
        double gl = cos(angle) * amp;
        double gr = sin(angle) * amp;
        double decay_k = (wt == WAVE_PLUCK) ? 2.2 : (wt == WAVE_FM ? 1.1 : 0.0);
        double held_end = (dur < att) ? (dur / att) : (decay_k > 0.0 ? exp(-decay_k * (dur - att)) : 1.0);

        double phase = 0.0;
        for (size_t f = 0; f < len; f++) {
            double t = (double)f / (double)sample_rate;
            double env = 0.0;
            if (t < dur) {
                env = (t < att) ? (t / att) : (decay_k > 0.0 ? exp(-decay_k * (t - att)) : 1.0);
            } else {
                double rt = (t - dur) / rel;
                env = held_end * (rt < 1.0 ? 1.0 - rt : 0.0);
            }
            double s = synth_sample(wt, phase, t, &rng) * env;
            size_t idx = (start_f + f) * 2;
            mix[idx] += (float)(s * gl);
            mix[idx + 1] += (float)(s * gr);
            phase += step;
            if (phase >= 1.0) phase -= floor(phase);
        }
    }

    free(md.notes);
    free(md.tempos);

    if (wav_create(audio, sample_rate, 2, total_frames * 2) != 0) {
        free(mix);
        return -1;
    }

    float peak = 0.0f;
    for (size_t i = 0; i < total_frames * 2; i++) {
        float v = fabsf(mix[i]);
        if (v > peak) peak = v;
    }
    double norm = (peak > 1e-5f) ? (0.88 / (double)peak) * 32767.0 : 0.0;
    for (size_t i = 0; i < total_frames * 2; i++) {
        audio->samples[i] = clamp_int16((int32_t)(mix[i] * norm));
    }
    free(mix);

    wav_set_metadata(audio, md.title[0] ? md.title : NULL, "MIDI Synth", "Rendered by wavtool");
    return 0;
}
