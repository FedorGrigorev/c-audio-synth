#define _POSIX_C_SOURCE 200809L

#include "tui.h"
#include "edit.h"
#include "effects.h"
#include "midi.h"
#include "synth.h"
#include "wav.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

enum {
    KEY_UP = 1000,
    KEY_DOWN,
    KEY_LEFT,
    KEY_RIGHT,
    KEY_PGUP,
    KEY_PGDN,
    KEY_ENTER
};

typedef struct {
    char name[256];
    int is_dir;
    off_t size;
} FileEntry;

typedef struct {
    WavAudio audio;
    int loaded;
    pid_t play_pid;
    int playing_temp;
    struct timespec play_start;
    double play_dur;
    char play_label[128];
    char path[1024];
    char cwd[512];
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

static const char *base_name(const char *p) {
    const char *slash = strrchr(p, '/');
    return slash ? slash + 1 : p;
}

static int ci_cmp(const char *a, const char *b) {
    while (*a && *b) {
        int ca = tolower((unsigned char)*a);
        int cb = tolower((unsigned char)*b);
        if (ca != cb) return ca - cb;
        a++;
        b++;
    }
    return tolower((unsigned char)*a) - tolower((unsigned char)*b);
}

static int has_ext_ci(const char *path, const char *ext) {
    const char *name = base_name(path);
    const char *dot = strrchr(name, '.');
    return dot && ci_cmp(dot, ext) == 0;
}

static int is_midi_file(const char *path) {
    return has_ext_ci(path, ".mid") || has_ext_ci(path, ".midi");
}

static int is_media_file(const char *path) {
    return is_midi_file(path) || has_ext_ci(path, ".wav") || has_ext_ci(path, ".mp3") ||
           has_ext_ci(path, ".flac") || has_ext_ci(path, ".ogg") ||
           has_ext_ci(path, ".m4a") || has_ext_ci(path, ".opus");
}

static long long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000LL + ts.tv_nsec / 1000000LL;
}

static double playback_elapsed(const TuiState *st) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    double e = (double)(now.tv_sec - st->play_start.tv_sec)
             + (double)(now.tv_nsec - st->play_start.tv_nsec) / 1e9;
    return e < 0.0 ? 0.0 : e;
}

static double probe_duration(const char *path) {
    if (is_midi_file(path) || strchr(path, '\'')) return 0.0;
    char cmd[1200];
    int n = snprintf(cmd, sizeof(cmd),
                     "ffprobe -v error -show_entries format=duration -of default=noprint_wrappers=1:nokey=1 '%s' 2>/dev/null",
                     path);
    if (n <= 0 || (size_t)n >= sizeof(cmd)) return 0.0;
    FILE *p = popen(cmd, "r");
    if (!p) return 0.0;
    char line[64] = {0};
    double dur = 0.0;
    if (fgets(line, sizeof(line), p)) {
        char *end = NULL;
        double v = strtod(line, &end);
        if (v > 0.0) dur = v;
    }
    pclose(p);
    return dur;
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
            if (res > 0 && WIFEXITED(status) && WEXITSTATUS(status) == 127) {
                snprintf(st->status, sizeof(st->status), "Playback failed: install ffplay or aplay.");
            } else if (res > 0 && (!WIFEXITED(status) || WEXITSTATUS(status) != 0)) {
                snprintf(st->status, sizeof(st->status), "Playback failed (exit code %d).",
                         WIFEXITED(status) ? WEXITSTATUS(status) : -1);
            } else {
                snprintf(st->status, sizeof(st->status), "Playback finished.");
            }
            return 1;
        }
    }
    return 0;
}

static int start_playback_file(TuiState *st, const char *filepath, int is_temp, double dur, const char *label) {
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
    st->play_dur = dur;
    clock_gettime(CLOCK_MONOTONIC, &st->play_start);
    snprintf(st->play_label, sizeof(st->play_label), "%.120s", label ? label : base_name(filepath));
    return 0;
}

static void print_progress_bar(const TuiState *st) {
    if (st->play_pid <= 0) return;

    double elapsed = playback_elapsed(st);
    int em = (int)(elapsed / 60.0);
    int es = (int)elapsed % 60;

    if (st->play_dur > 0.0) {
        if (elapsed > st->play_dur) elapsed = st->play_dur;
        em = (int)(elapsed / 60.0);
        es = (int)elapsed % 60;
        int tm = (int)(st->play_dur / 60.0);
        int ts = (int)st->play_dur % 60;
        const int cols = 28;
        int filled = (int)((elapsed / st->play_dur) * cols);
        if (filled > cols) filled = cols;

        printf("\033[1;32mPlay:\033[0m [");
        for (int i = 0; i < cols; i++) printf("%s", i < filled ? "█" : "░");
        printf("] %02d:%02d / %02d:%02d  %.24s\033[K\n", em, es, tm, ts, st->play_label);
    } else {
        printf("\033[1;32mPlay:\033[0m [Playing %02d:%02d]  %.40s\033[K\n", em, es, st->play_label);
    }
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
        printf("] Peak: -inf dBFS\033[K\n");
    } else {
        double dbfs = 20.0 * log10((double)global_peak / 32768.0);
        printf("] Peak: %.1f dBFS%s\033[K\n", dbfs, global_peak >= 32767 ? " [CLIP]" : "");
    }
}

static void draw_ui(const TuiState *st, int selected) {
    static const char *items[] = {
        "Load audio / MIDI file (browser)",
        "Synthesize waveform (7 voices)",
        "Render MIDI file (.mid) with synth voice",
        "Edit metadata (title / author / description)",
        "Trim track (start & end seconds)",
        "Merge / append another audio or MIDI file",
        "Crossfade / mix with another track",
        "Apply audio effect",
        "Play / Stop loaded track [Space]",
        "Play any file from disk (browser)",
        "Save audio (.wav / .mp3 / .flac / .ogg)",
        "Quit"
    };
    const int count = 12;

    printf("\033[H\033[1;36m=== WAVTOOL AUDIO STUDIO ===\033[0m%s\033[K\n",
           st->play_pid > 0 ? "  \033[1;32m[Space/s: Stop]\033[0m" : "");
    if (st->loaded) {
        double dur = (double)st->audio.num_samples /
                     (st->audio.format.sample_rate * st->audio.format.num_channels);
        printf("File: %.42s | %u Hz, %u ch | %.2f sec\033[K\n",
               base_name(st->path), st->audio.format.sample_rate, st->audio.format.num_channels, dur);
        print_waveform_bar(&st->audio);
        if (st->audio.meta.title[0] || st->audio.meta.author[0]) {
            printf("Meta: \"%.36s\" by %.28s\033[K\n",
                   st->audio.meta.title[0] ? st->audio.meta.title : "Untitled",
                   st->audio.meta.author[0] ? st->audio.meta.author : "Unknown");
        }
    } else {
        printf("File: [No audio loaded]\033[K\n");
    }
    print_progress_bar(st);
    printf("------------------------------------------------------------------\033[K\n");

    for (int i = 0; i < count; i++) {
        if (i == selected) {
            printf(" \033[7m > %2d. %-50s \033[0m\033[K\n", i + 1, items[i]);
        } else {
            printf("    %2d. %s\033[K\n", i + 1, items[i]);
        }
    }

    printf("------------------------------------------------------------------\033[K\n");
    printf("Status: \033[33m%.90s\033[0m\033[K\n", st->status);
    printf("Keys: Arrows/jk | Enter or 1-9 | Space: Play/Stop | s: Stop | q: Quit\033[K\033[J");
    fflush(stdout);
}

static int read_key(TuiState *st, void (*redraw)(const void *ctx), const void *ctx) {
    long long last_refresh = now_ms();
    char c = 0;

    while (1) {
        ssize_t r = read(STDIN_FILENO, &c, 1);
        if (r == 1) break;
        if (r < 0 && errno != EINTR && errno != EAGAIN) return 'q';

        int ended = poll_playback(st);
        long long t = now_ms();
        if (ended || (st->play_pid > 0 && t - last_refresh >= 200)) {
            redraw(ctx);
            last_refresh = t;
        }
    }

    if (c == '\r' || c == '\n') return KEY_ENTER;
    if (c == '\033') {
        char seq[3] = {0};
        if (read(STDIN_FILENO, &seq[0], 1) == 1 && seq[0] == '[' && read(STDIN_FILENO, &seq[1], 1) == 1) {
            if (seq[1] == 'A') return KEY_UP;
            if (seq[1] == 'B') return KEY_DOWN;
            if (seq[1] == 'C') return KEY_RIGHT;
            if (seq[1] == 'D') return KEY_LEFT;
            if ((seq[1] == '5' || seq[1] == '6') && read(STDIN_FILENO, &seq[2], 1) == 1 && seq[2] == '~') {
                return seq[1] == '5' ? KEY_PGUP : KEY_PGDN;
            }
        }
        return 27;
    }
    return (unsigned char)c;
}

typedef struct {
    const TuiState *st;
    int selected;
} MainCtx;

static void redraw_main(const void *p) {
    const MainCtx *c = (const MainCtx *)p;
    draw_ui(c->st, c->selected);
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

static int prompt_double_def(const char *label, double def, double *out) {
    char buf[64];
    if (!prompt_str(label, buf, sizeof(buf))) {
        *out = def;
        return 1;
    }
    char *end = NULL;
    double val = strtod(buf, &end);
    if (*end != '\0') return 0;
    *out = val;
    return 1;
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

static int cmp_entry(const void *pa, const void *pb) {
    const FileEntry *a = (const FileEntry *)pa;
    const FileEntry *b = (const FileEntry *)pb;
    if (strcmp(a->name, "..") == 0) return -1;
    if (strcmp(b->name, "..") == 0) return 1;
    if (a->is_dir != b->is_dir) return b->is_dir - a->is_dir;
    return ci_cmp(a->name, b->name);
}

static size_t load_dir_entries(const char *dir, int only_midi, int show_all, FileEntry **out) {
    DIR *dp = opendir(dir);
    if (!dp) { *out = NULL; return 0; }

    FileEntry *list = NULL;
    size_t count = 0, cap = 0;

    if (strcmp(dir, "/") != 0) {
        list = malloc(sizeof(FileEntry));
        if (!list) { closedir(dp); *out = NULL; return 0; }
        cap = 1;
        snprintf(list[0].name, sizeof(list[0].name), "..");
        list[0].is_dir = 1;
        list[0].size = 0;
        count = 1;
    }

    struct dirent *de;
    while ((de = readdir(dp)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char full[1024];
        int n = (strcmp(dir, "/") == 0)
            ? snprintf(full, sizeof(full), "/%.255s", de->d_name)
            : snprintf(full, sizeof(full), "%.511s/%.255s", dir, de->d_name);
        if (n <= 0 || (size_t)n >= sizeof(full)) continue;

        struct stat sb;
        if (stat(full, &sb) != 0) continue;
        int is_dir = S_ISDIR(sb.st_mode);
        if (!is_dir && !show_all) {
            if (only_midi ? !is_midi_file(de->d_name) : !is_media_file(de->d_name)) continue;
        }

        if (count == cap) {
            size_t ncap = cap ? cap * 2 : 32;
            FileEntry *tmp = realloc(list, ncap * sizeof(FileEntry));
            if (!tmp) break;
            list = tmp;
            cap = ncap;
        }
        snprintf(list[count].name, sizeof(list[count].name), "%s", de->d_name);
        list[count].is_dir = is_dir;
        list[count].size = sb.st_size;
        count++;
    }
    closedir(dp);

    if (count > 1) qsort(list, count, sizeof(FileEntry), cmp_entry);
    *out = list;
    return count;
}

static void go_parent_dir(char *cwd) {
    size_t len = strlen(cwd);
    while (len > 1 && cwd[len - 1] == '/') cwd[--len] = '\0';
    char *slash = strrchr(cwd, '/');
    if (!slash || slash == cwd) {
        cwd[0] = '/';
        cwd[1] = '\0';
    } else {
        *slash = '\0';
    }
}

static void format_size(off_t bytes, char *buf, size_t cap) {
    if (bytes >= 1024 * 1024) snprintf(buf, cap, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    else if (bytes >= 1024) snprintf(buf, cap, "%.0f KB", (double)bytes / 1024.0);
    else snprintf(buf, cap, "%ld B", (long)bytes);
}

typedef struct {
    const TuiState *st;
    const char *title;
    const FileEntry *entries;
    size_t count;
    size_t sel;
    size_t scroll;
    int show_all;
    int only_midi;
} BrowserCtx;

static void draw_browser(const void *p) {
    const BrowserCtx *b = (const BrowserCtx *)p;
    const size_t view = 14;

    printf("\033[H\033[1;36m=== %.40s ===\033[0m  [%s]\033[K\n",
           b->title, b->show_all ? "All files" : (b->only_midi ? "MIDI only" : "Audio/MIDI"));
    printf("Dir: %.70s\033[K\n", b->st->cwd);
    print_progress_bar(b->st);
    printf("------------------------------------------------------------------\033[K\n");

    if (b->count == 0) {
        printf("  (no matching files - press 'a' to show all)\033[K\n");
    } else {
        size_t end = b->scroll + view;
        if (end > b->count) end = b->count;
        for (size_t i = b->scroll; i < end; i++) {
            const FileEntry *e = &b->entries[i];
            char sz[24] = "";
            if (!e->is_dir) format_size(e->size, sz, sizeof(sz));
            if (i == b->sel) {
                printf(" \033[7m > %-48.48s%s %9s \033[0m\033[K\n",
                       e->name, e->is_dir ? "/" : " ", e->is_dir ? "<DIR>" : sz);
            } else if (e->is_dir) {
                printf("    \033[36m%-48.48s/\033[0m %9s\033[K\n", e->name, "<DIR>");
            } else {
                printf("    %-48.48s  %9s\033[K\n", e->name, sz);
            }
        }
    }

    printf("------------------------------------------------------------------\033[K\n");
    printf("Arrows/hjkl | PgUp/PgDn | Enter: Open | a: All | t: Type | q/Esc: Cancel\033[K\033[J");
    fflush(stdout);
}

static int browse_file(TuiState *st, const char *title, int only_midi, char *out, size_t out_sz) {
    int show_all = 0;
    FileEntry *entries = NULL;
    size_t count = load_dir_entries(st->cwd, only_midi, show_all, &entries);
    size_t sel = 0, scroll = 0;
    const size_t view = 14;
    int result = 0;

    while (1) {
        if (sel >= count) sel = count ? count - 1 : 0;
        if (sel < scroll) scroll = sel;
        if (sel >= scroll + view) scroll = sel - view + 1;

        BrowserCtx ctx = {st, title, entries, count, sel, scroll, show_all, only_midi};
        draw_browser(&ctx);
        int key = read_key(st, draw_browser, &ctx);

        if (key == KEY_UP || key == 'k') {
            if (count > 0) sel = (sel + count - 1) % count;
        } else if (key == KEY_DOWN || key == 'j') {
            if (count > 0) sel = (sel + 1) % count;
        } else if (key == KEY_PGUP) {
            sel = (sel > 12) ? sel - 12 : 0;
        } else if (key == KEY_PGDN) {
            if (count > 0) sel = (sel + 12 < count) ? sel + 12 : count - 1;
        } else if (key == KEY_LEFT || key == 'h' || key == 127 || key == '\b') {
            go_parent_dir(st->cwd);
            free(entries);
            count = load_dir_entries(st->cwd, only_midi, show_all, &entries);
            sel = scroll = 0;
        } else if (key == 'a' || key == 'A') {
            show_all = !show_all;
            free(entries);
            count = load_dir_entries(st->cwd, only_midi, show_all, &entries);
            sel = scroll = 0;
        } else if (key == 't' || key == 'T') {
            if (prompt_str("Type full or relative path", out, out_sz)) {
                result = 1;
                break;
            }
        } else if (key == ' ') {
            if (st->play_pid > 0) stop_playback(st);
        } else if (key == 's' || key == 'S') {
            stop_playback(st);
        } else if (key == 'q' || key == 'Q' || key == 27) {
            break;
        } else if ((key == KEY_ENTER || key == KEY_RIGHT || key == 'l') && count > 0) {
            const FileEntry *e = &entries[sel];
            if (e->is_dir) {
                if (strcmp(e->name, "..") == 0) {
                    go_parent_dir(st->cwd);
                } else {
                    char next[1024];
                    int n = (strcmp(st->cwd, "/") == 0)
                        ? snprintf(next, sizeof(next), "/%.255s", e->name)
                        : snprintf(next, sizeof(next), "%.511s/%.255s", st->cwd, e->name);
                    if (n > 0 && n < (int)sizeof(st->cwd)) memcpy(st->cwd, next, (size_t)n + 1);
                }
                free(entries);
                count = load_dir_entries(st->cwd, only_midi, show_all, &entries);
                sel = scroll = 0;
            } else if (key == KEY_ENTER) {
                int n = (strcmp(st->cwd, "/") == 0)
                    ? snprintf(out, out_sz, "/%.255s", e->name)
                    : snprintf(out, out_sz, "%.511s/%.255s", st->cwd, e->name);
                if (n > 0 && (size_t)n < out_sz) {
                    result = 1;
                    break;
                }
            }
        }
    }

    free(entries);
    printf("\033[2J\033[H");
    return result;
}

static int load_any_audio(const char *path, WavAudio *dst) {
    if (is_midi_file(path)) return midi_render(path, dst, 44100, WAVE_PLUCK, 1);
    return wav_load(path, dst);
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
    double dur = (double)st->audio.num_samples / (st->audio.format.sample_rate * st->audio.format.num_channels);
    if (wav_save(tmp, &st->audio) == 0 && start_playback_file(st, tmp, 1, dur, base_name(st->path)) == 0) {
        snprintf(st->status, sizeof(st->status), "Playing loaded track...");
    } else {
        snprintf(st->status, sizeof(st->status), "Failed to start playback (check ffplay/aplay).");
    }
}

static void execute_action(TuiState *st, int action, int *running) {
    char buf[1024], title[128], author[128], desc[256];

    if (action == 11) {
        *running = 0;
        return;
    }
    if (((action >= 3 && action <= 7) || action == 10) && !st->loaded) {
        snprintf(st->status, sizeof(st->status), "Load, synthesize, or render a track first.");
        return;
    }

    if (action == 0) {
        if (!browse_file(st, "LOAD AUDIO / MIDI FILE", 0, buf, sizeof(buf))) return;
        WavAudio next = {0};
        if (load_any_audio(buf, &next) == 0) {
            if (st->loaded) wav_free(&st->audio);
            st->audio = next;
            st->loaded = 1;
            snprintf(st->path, sizeof(st->path), "%s", buf);
            snprintf(st->status, sizeof(st->status), "Loaded '%.200s'.", base_name(buf));
        } else {
            snprintf(st->status, sizeof(st->status), "Failed to load '%.200s'.", base_name(buf));
        }
    } else if (action == 1) {
        int w = 0;
        double freq = 0.0, dur = 0.0;
        if (!prompt_int("Voice [1=Sine 2=Square 3=Triangle 4=Saw 5=Noise 6=Pluck 7=FM]", &w) || w < 1 || w > 7 ||
            !prompt_double("Frequency Hz (e.g. 440)", &freq) ||
            !prompt_double("Duration sec (e.g. 3.0)", &dur)) {
            snprintf(st->status, sizeof(st->status), "Invalid synth parameters.");
            return;
        }
        WavAudio next = {0};
        WaveType wt = (WaveType)(w - 1);
        if (wav_synth_generate(&next, wt, freq, dur, 44100) == 0) {
            if (st->loaded) wav_free(&st->audio);
            st->audio = next;
            st->loaded = 1;
            snprintf(st->path, sizeof(st->path), "%s_%.0fHz.wav", synth_wave_name(wt), freq);
            snprintf(st->status, sizeof(st->status), "Generated %.2f sec %s @ %.1f Hz.", dur, synth_wave_name(wt), freq);
        } else {
            snprintf(st->status, sizeof(st->status), "Synthesis failed.");
        }
    } else if (action == 2) {
        if (!browse_file(st, "SELECT MIDI FILE", 1, buf, sizeof(buf))) return;
        int choice = 0;
        if (!prompt_int("Voice [0=Auto GM+Drums 1=Sine 2=Square 3=Tri 4=Saw 5=Noise 6=Pluck 7=FM]", &choice) ||
            choice < 0 || choice > 7) {
            snprintf(st->status, sizeof(st->status), "Invalid voice selection.");
            return;
        }
        WaveType wt = (choice == 0) ? WAVE_PLUCK : (WaveType)(choice - 1);
        WavAudio next = {0};
        if (midi_render(buf, &next, 44100, wt, choice == 0) == 0) {
            if (st->loaded) wav_free(&st->audio);
            st->audio = next;
            st->loaded = 1;
            snprintf(st->path, sizeof(st->path), "%s", buf);
            snprintf(st->status, sizeof(st->status), "Rendered MIDI '%.180s' (%s).",
                     base_name(buf), choice == 0 ? "Auto GM" : synth_wave_name(wt));
        } else {
            snprintf(st->status, sizeof(st->status), "Failed to render MIDI '%.180s'.", base_name(buf));
        }
    } else if (action == 3) {
        prompt_str("Title (Enter to skip)", title, sizeof(title));
        prompt_str("Author (Enter to skip)", author, sizeof(author));
        prompt_str("Description (Enter to skip)", desc, sizeof(desc));
        wav_set_metadata(&st->audio, title[0] ? title : NULL, author[0] ? author : NULL, desc[0] ? desc : NULL);
        snprintf(st->status, sizeof(st->status), "Metadata updated.");
    } else if (action == 4) {
        double s = 0.0, e = 0.0;
        if (prompt_double("Start time (sec)", &s) && prompt_double("End time (sec)", &e)) {
            if (wav_trim(&st->audio, s, e) == 0) {
                snprintf(st->status, sizeof(st->status), "Trimmed to [%.2f s - %.2f s].", s, e);
            } else {
                snprintf(st->status, sizeof(st->status), "Trim failed (check start < end).");
            }
        }
    } else if (action == 5) {
        if (!browse_file(st, "APPEND AUDIO / MIDI TRACK", 0, buf, sizeof(buf))) return;
        WavAudio second = {0}, merged = {0};
        if (load_any_audio(buf, &second) == 0) {
            if (wav_merge(&merged, &st->audio, &second) == 0) {
                wav_free(&st->audio);
                st->audio = merged;
                snprintf(st->status, sizeof(st->status), "Merged '%.180s' onto end.", base_name(buf));
            } else {
                snprintf(st->status, sizeof(st->status), "Merge failed (rates/channels differ; try Mix).");
            }
            wav_free(&second);
        } else {
            snprintf(st->status, sizeof(st->status), "Failed to load '%.180s'.", base_name(buf));
        }
    } else if (action == 6) {
        if (!browse_file(st, "CROSSFADE WITH SECOND TRACK", 0, buf, sizeof(buf))) return;
        double fade_sec = 3.0;
        if (!prompt_double_def("Crossfade overlap sec [Enter=3.0]", 3.0, &fade_sec) || !(fade_sec >= 0.0)) {
            snprintf(st->status, sizeof(st->status), "Invalid crossfade duration (must be >= 0).");
            return;
        }
        WavAudio second = {0}, mixed = {0};
        if (load_any_audio(buf, &second) == 0) {
            if (wav_mix(&mixed, &st->audio, &second, fade_sec) == 0) {
                wav_free(&st->audio);
                st->audio = mixed;
                snprintf(st->status, sizeof(st->status), "Crossfaded with '%.180s' (%.2fs).",
                         base_name(buf), fade_sec);
            } else {
                snprintf(st->status, sizeof(st->status), "Mix failed (check crossfade >= 0).");
            }
            wav_free(&second);
        } else {
            snprintf(st->status, sizeof(st->status), "Failed to load '%.180s'.", base_name(buf));
        }
    } else if (action == 7) {
        handle_effects(st);
    } else if (action == 8) {
        toggle_loaded_playback(st);
    } else if (action == 9) {
        if (!browse_file(st, "PLAY AUDIO FILE FROM DISK", 0, buf, sizeof(buf))) return;
        if (access(buf, R_OK) != 0) {
            snprintf(st->status, sizeof(st->status), "Cannot open '%.180s'.", base_name(buf));
        } else if (is_midi_file(buf)) {
            WavAudio rendered = {0};
            const char *tmp = "/tmp/wavtool_preview.wav";
            if (midi_render(buf, &rendered, 44100, WAVE_PLUCK, 1) == 0 && wav_save(tmp, &rendered) == 0) {
                double dur = (double)rendered.num_samples / (rendered.format.sample_rate * rendered.format.num_channels);
                if (start_playback_file(st, tmp, 1, dur, base_name(buf)) == 0) {
                    snprintf(st->status, sizeof(st->status), "Playing MIDI '%.180s'...", base_name(buf));
                }
            } else {
                snprintf(st->status, sizeof(st->status), "Failed to play MIDI '%.180s'.", base_name(buf));
            }
            wav_free(&rendered);
        } else {
            double dur = probe_duration(buf);
            if (start_playback_file(st, buf, 0, dur, base_name(buf)) == 0) {
                snprintf(st->status, sizeof(st->status), "Playing '%.180s'...", base_name(buf));
            } else {
                snprintf(st->status, sizeof(st->status), "Failed to play '%.180s'.", base_name(buf));
            }
        }
    } else if (action == 10) {
        if (!prompt_str("Output path (.wav / .mp3 / .flac / .ogg)", buf, sizeof(buf))) return;
        if (wav_save(buf, &st->audio) == 0) {
            snprintf(st->path, sizeof(st->path), "%s", buf);
            snprintf(st->status, sizeof(st->status), "Saved '%.200s'.", base_name(buf));
        } else {
            snprintf(st->status, sizeof(st->status), "Failed to save '%.200s'.", base_name(buf));
        }
    }
}

int tui_run(void) {
    TuiState st = {0};
    if (!getcwd(st.cwd, sizeof(st.cwd))) snprintf(st.cwd, sizeof(st.cwd), ".");
    snprintf(st.status, sizeof(st.status), "Ready.");
    int selected = 0;
    int running = 1;

    term_raw();
    printf("\033[2J\033[H");
    while (running) {
        poll_playback(&st);
        MainCtx ctx = {&st, selected};
        draw_ui(&st, selected);
        int key = read_key(&st, redraw_main, &ctx);
        if (key == KEY_UP || key == 'k') {
            selected = (selected + 11) % 12;
        } else if (key == KEY_DOWN || key == 'j') {
            selected = (selected + 1) % 12;
        } else if (key >= '1' && key <= '9') {
            selected = key - '1';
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
