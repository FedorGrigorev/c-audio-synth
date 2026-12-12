#define _POSIX_C_SOURCE 200809L


#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include "../include/edit.h"
#include "../include/effects.h"
#include "../include/synth.h"

enum { KEY_UP = 1000, KEY_DOWN = 1001, KEY_ENTER = 1002 };

typedef struct {
    WavAudio audio;
    int loaded;
    pid_t play_pid;
    int playing_temp;
    char path[256];
    char status[512];
} TuiState;

static struct termios orig_term;
static int raw_enabled = 0;

static void term_cooked(void) {
    if (raw_enabled) {
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &orig_term);
        printf("\033[?25h");
        fflush(stdout);
        raw_enabled = 0;
    }
}

static void term_raw(void) {
    if (!raw_enabled) {
        tcgetattr(STDIN_FILENO, &orig_term);
        atexit(term_cooked);
        struct termios raw = orig_term;
        raw.c_lflag &= ~(tcflag_t)(ECHO | ICANON);
        raw.c_cc[VMIN] = 0;
        raw.c_cc[VTIME] = 1;
        tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw);
        printf("\033[?25l");
        fflush(stdout);
        raw_enabled = 1;
    }
}

static void stop_playback(TuiState *st) {
    if (st->play_pid > 0) {
        kill(-st->play_pid, SIGTERM);
        kill(st->play_pid, SIGTERM);
        if (waitpid(st->play_pid, NULL, WNOHANG) == 0) {
            struct timespec ts = {0, 20000000L};
            nanosleep(&ts, NULL);
            if (waitpid(st->play_pid, NULL, WNOHANG) == 0) {
                kill(-st->play_pid, SIGKILL);
                kill(st->play_pid, SIGKILL);
                waitpid(st->play_pid, NULL, 0);
            }
        }
        st->play_pid = 0;
    }
    if (st->playing_temp) {
        remove("/tmp/wavtool_preview.wav");
        st->playing_temp = 0;
    }
}

static int poll_playback(TuiState *st) {
    if (st->play_pid > 0) {
        int status = 0;
        pid_t res = waitpid(st->play_pid, &status, WNOHANG);
        if (res > 0 || (res < 0 && errno == ECHILD)) {
            st->play_pid = 0;
            if (st->playing_temp) {
                remove("/tmp/wavtool_preview.wav");
                st->playing_temp = 0;
            }
            snprintf(st->status, sizeof(st->status), "Playback finished.");
            return 1;
        }
    }
    return 0;
}

static int start_playback_file(TuiState *st, const char *filepath, int is_temp) {
    stop_playback(st);

    pid_t pid = fork();
    if (pid < 0) {
        if (is_temp) remove(filepath);
        return -1;
    }
    if (pid == 0) {
        setpgid(0, 0);
        int devnull = open("/dev/null", O_RDWR);
        if (devnull >= 0) {
            dup2(devnull, STDIN_FILENO);
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            if (devnull > 2) close(devnull);
        }
        execlp("ffplay", "ffplay", "-nodisp", "-autoexit", "-loglevel", "quiet", filepath, (char *)NULL);
        execlp("aplay", "aplay", "-q", filepath, (char *)NULL);
        _exit(127);
    }

    st->play_pid = pid;
    st->playing_temp = is_temp;
    return 0;
}

static void print_waveform_bar(const WavAudio *audio) {
    static const char *bars[8] = {"▁", "▂", "▃", "▄", "▅", "▆", "▇", "█"};
    const size_t cols = 48;
    uint16_t ch = audio->format.num_channels ? audio->format.num_channels : 1;
    size_t total_frames = audio->num_samples / ch;

    int32_t global_peak = 0;
    for (size_t i = 0; i < audio->num_samples; i++) {
        int32_t v = audio->samples[i] < 0 ? -(int32_t)audio->samples[i] : (int32_t)audio->samples[i];
        if (v > global_peak) global_peak = v;
    }

    printf("Wave: [");
    for (size_t c = 0; c < cols; c++) {
        size_t start = (c * total_frames) / cols;
        size_t end = ((c + 1) * total_frames) / cols;
        if (end <= start) end = start + 1;
        if (end > total_frames) end = total_frames;

        int32_t bucket_peak = 0;
        for (size_t f = start; f < end; f++) {
            for (uint16_t k = 0; k < ch; k++) {
                int32_t v = audio->samples[f * ch + k];
                if (v < 0) v = -v;
                if (v > bucket_peak) bucket_peak = v;
            }
        }
        int level = (int)((bucket_peak * 7) / 32768);
        if (level < 0) level = 0;
        if (level > 7) level = 7;
        printf("%s", bars[level]);
    }

    if (global_peak == 0) {
        printf("] Peak: -inf dBFS\n");
    } else {
        double dbfs = 20.0 * log10((double)global_peak / 32768.0);
        printf("] Peak: %.1f dBFS%s\n", dbfs, global_peak >= 32767 ? " [CLIP]" : "");
    }
}

static void draw_ui(const TuiState *st, int selected) {
    static const char *items[] = {
        "Load audio file (.wav / .mp3 / .flac)",
        "Synthesize waveform (sine / square / triangle)",
        "Edit metadata (title / author / description)",
        "Trim track (start & end seconds)",
        "Merge / append another audio file",
        "Apply audio effect",
        "Play / Stop loaded track [Space]",
        "Play any audio file from disk",
        "Save audio (.wav / .mp3 / .flac / .ogg)",
        "Quit"
    };
    const int count = 10;

    printf("\033[2J\033[H");
    printf("\033[1;36m=== WAVTOOL AUDIO STUDIO ===\033[0m%s\n",
           st->play_pid > 0 ? "  \033[1;32m[PLAYING - press Space or 's' to stop]\033[0m" : "");
    if (st->loaded) {
        double dur = (double)st->audio.num_samples /
                     (st->audio.format.sample_rate * st->audio.format.num_channels);
        printf("File: %s | %u Hz, %u ch | %.2f sec (%zu samples)\n",
               st->path, st->audio.format.sample_rate, st->audio.format.num_channels,
               dur, st->audio.num_samples);
        print_waveform_bar(&st->audio);
        if (st->audio.meta.title[0] || st->audio.meta.author[0]) {
            printf("Meta: \"%s\" by %s\n",
                   st->audio.meta.title[0] ? st->audio.meta.title : "Untitled",
                   st->audio.meta.author[0] ? st->audio.meta.author : "Unknown");
        }
    } else {
        printf("File: [No audio loaded]\n");
    }
    printf("------------------------------------------------------------------\n");

    for (int i = 0; i < count; i++) {
        int label_num = (i + 1) % 10;
        if (i == selected) {
            printf(" \033[7m > %d. %-54s \033[0m\n", label_num, items[i]);
        } else {
            printf("    %d. %s\n", label_num, items[i]);
        }
    }

    printf("------------------------------------------------------------------\n");
    printf("Status: \033[33m%s\033[0m\n", st->status);
    printf("Keys: Up/Down or j/k | Enter or 1-9 | Space: Play/Stop | s: Stop | 0/q: Quit\n");
    fflush(stdout);
}

static int read_key(TuiState *st, int selected) {
    char c = 0;
    while (read(STDIN_FILENO, &c, 1) != 1) {
        if (poll_playback(st)) {
            draw_ui(st, selected);
        }
    }
    if (c == '\r' || c == '\n') return KEY_ENTER;
    if (c == '\033') {
        char seq[2] = {0};
        if (read(STDIN_FILENO, &seq[0], 1) == 1 && read(STDIN_FILENO, &seq[1], 1) == 1 && seq[0] == '[') {
            if (seq[1] == 'A') return KEY_UP;
            if (seq[1] == 'B') return KEY_DOWN;
        }
        return 27;
    }
    return (unsigned char)c;
}

static int prompt_str(const char *label, char *buf, size_t size) {
    term_cooked();
    printf("\n%s: ", label);
    fflush(stdout);
    int ok = 0;
    if (fgets(buf, (int)size, stdin)) {
        buf[strcspn(buf, "\r\n")] = '\0';
        ok = (buf[0] != '\0');
    }
    term_raw();
    return ok;
}

static int prompt_double(const char *label, double *out) {
    char buf[64];
    if (!prompt_str(label, buf, sizeof(buf))) return 0;
    char *end = NULL;
    double val = strtod(buf, &end);
    if (*end != '\0') return 0;
    *out = val;
    return 1;
}

static int prompt_int(const char *label, int *out) {
    char buf[64];
    if (!prompt_str(label, buf, sizeof(buf))) return 0;
    char *end = NULL;
    long val = strtol(buf, &end, 10);
    if (*end != '\0') return 0;
    *out = (int)val;
    return 1;
}

static void handle_effects(TuiState *st) {
    int choice = 0;
    if (!prompt_int("Effect [1=Volume 2=Fade 3=Echo 4=Reverse 5=Tremolo 6=Overdrive 7=Bitcrush 8=Slowed+Reverb]", &choice)) {
        snprintf(st->status, sizeof(st->status), "Invalid effect selection.");
        return;
    }

    int rc = -1;
    double a = 0.0, b = 0.0;
    int x = 0, y = 0;

    switch (choice) {
        case 1:
            if (prompt_double("Gain multiplier (e.g. 1.5)", &a)) rc = wav_volume(&st->audio, a);
            break;
        case 2:
            if (prompt_double("Fade-in sec", &a) && prompt_double("Fade-out sec", &b)) rc = wav_fade(&st->audio, a, b);
            break;
        case 3:
            if (prompt_int("Delay ms (e.g. 300)", &x) && x >= 0 && prompt_double("Decay 0.0-1.0 (e.g. 0.45)", &a))
                rc = wav_echo(&st->audio, (uint32_t)x, a);
            break;
        case 4:
            rc = wav_reverse(&st->audio);
            break;
        case 5:
            if (prompt_double("LFO rate Hz (e.g. 5.0)", &a) && prompt_double("Depth 0.0-1.0 (e.g. 0.7)", &b))
                rc = wav_tremolo(&st->audio, a, b);
            break;
        case 6:
            if (prompt_double("Drive >= 1.0 (e.g. 4.0)", &a)) rc = wav_overdrive(&st->audio, a);
            break;
        case 7:
            if (prompt_int("Target bits 1-16 (e.g. 6)", &x) && x >= 1 && x <= 16 &&
                prompt_int("Downsample factor >= 1 (e.g. 8)", &y) && y >= 1)
                rc = wav_bitcrush(&st->audio, (uint8_t)x, (uint32_t)y);
            break;
        case 8:
            if (prompt_double("Speed 0.25-2.0 (e.g. 0.82)", &a) && prompt_double("Reverb wet 0.0-1.0 (e.g. 0.45)", &b))
                rc = wav_slowed_reverb(&st->audio, a, b);
            break;
        default:
            snprintf(st->status, sizeof(st->status), "Unknown effect number.");
            return;
    }

    snprintf(st->status, sizeof(st->status), "%s", rc == 0 ? "Effect applied." : "Effect failed (check parameters).");
}

static void toggle_loaded_playback(TuiState *st) {
    if (st->play_pid > 0) {
        stop_playback(st);
        snprintf(st->status, sizeof(st->status), "Playback stopped.");
        return;
    }
    if (!st->loaded) {
        snprintf(st->status, sizeof(st->status), "Load or synthesize an audio track first.");
        return;
    }

    const char *tmp = "/tmp/wavtool_preview.wav";
    if (wav_save(tmp, &st->audio) == 0 && start_playback_file(st, tmp, 1) == 0) {
        snprintf(st->status, sizeof(st->status), "Playing loaded track...");
    } else {
        snprintf(st->status, sizeof(st->status), "Failed to start playback (check ffplay/aplay).");
    }
}

static void execute_action(TuiState *st, int action, int *running) {
    char buf[256], title[128], author[128], desc[256];

    if (action == 9) {
        *running = 0;
        return;
    }
    if (((action >= 2 && action <= 6) || action == 8) && !st->loaded) {
        snprintf(st->status, sizeof(st->status), "Load or synthesize an audio track first.");
        return;
    }

    if (action == 0) {
        if (!prompt_str("Path to audio file", buf, sizeof(buf))) return;
        WavAudio next = {0};
        if (wav_load(buf, &next) == 0) {
            if (st->loaded) wav_free(&st->audio);
            st->audio = next;
            st->loaded = 1;
            snprintf(st->path, sizeof(st->path), "%s", buf);
            snprintf(st->status, sizeof(st->status), "Loaded '%s'.", buf);
        } else {
            snprintf(st->status, sizeof(st->status), "Failed to load '%s'.", buf);
        }
    } else if (action == 1) {
        int w = 0;
        double freq = 0.0, dur = 0.0;
        if (!prompt_int("Waveform [1=Sine 2=Square 3=Triangle]", &w) || w < 1 || w > 3 ||
            !prompt_double("Frequency Hz (e.g. 440)", &freq) ||
            !prompt_double("Duration sec (e.g. 3.0)", &dur)) {
            snprintf(st->status, sizeof(st->status), "Invalid synth parameters.");
            return;
        }
        WavAudio next = {0};
        if (wav_synth_generate(&next, (WaveType)(w - 1), freq, dur, 44100) == 0) {
            if (st->loaded) wav_free(&st->audio);
            st->audio = next;
            st->loaded = 1;
            snprintf(st->path, sizeof(st->path), "synth_%.0fHz.wav", freq);
            snprintf(st->status, sizeof(st->status), "Generated %.2f sec tone @ %.1f Hz.", dur, freq);
        } else {
            snprintf(st->status, sizeof(st->status), "Synthesis failed.");
        }
    } else if (action == 2) {
        prompt_str("Title (Enter to skip)", title, sizeof(title));
        prompt_str("Author (Enter to skip)", author, sizeof(author));
        prompt_str("Description (Enter to skip)", desc, sizeof(desc));
        wav_set_metadata(&st->audio, title[0] ? title : NULL, author[0] ? author : NULL, desc[0] ? desc : NULL);
        snprintf(st->status, sizeof(st->status), "Metadata updated.");
    } else if (action == 3) {
        double s = 0.0, e = 0.0;
        if (prompt_double("Start time (sec)", &s) && prompt_double("End time (sec)", &e)) {
            if (wav_trim(&st->audio, s, e) == 0) {
                snprintf(st->status, sizeof(st->status), "Trimmed to [%.2f s - %.2f s].", s, e);
            } else {
                snprintf(st->status, sizeof(st->status), "Trim failed (check start < end).");
            }
        }
    } else if (action == 4) {
        if (!prompt_str("Path to second audio file to append", buf, sizeof(buf))) return;
        WavAudio second = {0}, merged = {0};
        if (wav_load(buf, &second) == 0) {
            if (wav_merge(&merged, &st->audio, &second) == 0) {
                wav_free(&st->audio);
                st->audio = merged;
                snprintf(st->status, sizeof(st->status), "Merged '%s' onto end of track.", buf);
            } else {
                snprintf(st->status, sizeof(st->status), "Merge failed (sample rate/channels must match).");
            }
            wav_free(&second);
        } else {
            snprintf(st->status, sizeof(st->status), "Failed to load '%s'.", buf);
        }
    } else if (action == 5) {
        handle_effects(st);
    } else if (action == 6) {
        toggle_loaded_playback(st);
    } else if (action == 7) {
        if (!prompt_str("Path to audio file to play", buf, sizeof(buf))) return;
        if (access(buf, R_OK) != 0) {
            snprintf(st->status, sizeof(st->status), "Cannot open '%s'.", buf);
        } else if (start_playback_file(st, buf, 0) == 0) {
            snprintf(st->status, sizeof(st->status), "Playing '%s'...", buf);
        } else {
            snprintf(st->status, sizeof(st->status), "Failed to play '%s'.", buf);
        }
    } else if (action == 8) {
        if (!prompt_str("Output path (.wav / .mp3 / .flac / .ogg)", buf, sizeof(buf))) return;
        if (wav_save(buf, &st->audio) == 0) {
            snprintf(st->path, sizeof(st->path), "%s", buf);
            snprintf(st->status, sizeof(st->status), "Saved '%s'.", buf);
        } else {
            snprintf(st->status, sizeof(st->status), "Failed to save '%s'.", buf);
        }
    }
}

int tui_run(void) {
    TuiState st = {0};
    snprintf(st.status, sizeof(st.status), "Ready.");
    int selected = 0;
    int running = 1;

    term_raw();
    while (running) {
        poll_playback(&st);
        draw_ui(&st, selected);
        int key = read_key(&st, selected);
        if (key == KEY_UP || key == 'k') {
            selected = (selected + 9) % 10;
        } else if (key == KEY_DOWN || key == 'j') {
            selected = (selected + 1) % 10;
        } else if (key >= '1' && key <= '9') {
            selected = key - '1';
            execute_action(&st, selected, &running);
        } else if (key == '0') {
            selected = 9;
            execute_action(&st, selected, &running);
        } else if (key == KEY_ENTER) {
            execute_action(&st, selected, &running);
        } else if (key == ' ') {
            toggle_loaded_playback(&st);
        } else if (key == 's' || key == 'S') {
            stop_playback(&st);
            snprintf(st.status, sizeof(st.status), "Playback stopped.");
        } else if (key == 'q' || key == 'Q') {
            running = 0;
        }
    }

    stop_playback(&st);
    term_cooked();
    printf("\033[2J\033[H");
    if (st.loaded) wav_free(&st.audio);
    return 0;
}