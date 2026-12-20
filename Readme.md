# WAV Audio Editor & Mini-Synth

A lightweight C11 command-line and interactive terminal UI (TUI) application (`wavtool`) for loading, editing, mixing, synthesizing, rendering MIDI, previewing, and saving audio files. It operates directly on 16-bit PCM `.wav` sample buffers in memory while maintaining valid RIFF/WAVE binary headers and `LIST`/`INFO` metadata, using zero third-party C libraries (with optional `ffmpeg`/`ffplay`/`ffprobe`/`aplay` CLI tools for compressed formats and playback).

## Features

1. Audio I/O, Metadata & Format Conversion (`wav_load` / `wav_save` / `wav_set_metadata`)
    - Reads and writes uncompressed 16-bit PCM `.wav` files with `LIST`/`INFO` metadata tags (`INAM` title, `IART` author, `ICMT` description), and seamlessly handles compressed formats via `ffmpeg`.
    - Acceptance criteria:
        - Loads standard 16-bit PCM RIFF/WAVE files natively without invoking external tools, and falls back to `ffmpeg` decoding for compressed audio (`.mp3`, `.flac`, `.ogg`, `.m4a`, etc.) or non-16-bit WAV files.
        - Preserves and edits title, author, and description metadata inside properly padded `LIST`/`INFO` chunks on export.
        - Saves directly to PCM `.wav`, or automatically encodes to `.mp3`, `.flac`, `.ogg`, `.m4a`, and `.opus` via `ffmpeg` based on the output file extension.
        - 
3. Audio Effects Processing (`volume` / `fade` / `echo` / `reverse` / `tremolo` / `overdrive` / `bitcrush` / `slowed_reverb`)
    - Applies amplitude, envelope, delay, time, and distortion effects directly to the in-memory audio buffer.
    - Acceptance criteria:
        - Scales `int16_t` samples by the requested gain factor (`volume`) and applies linear fade-in/fade-out ramps (`fade`) without modifying samples outside the fade window.
        - Uses a dynamically allocated circular buffer to mix delayed samples (`delay_ms`, `decay`) back into the signal (`echo`) while clamping all output values to `[-32768, 32767]` to prevent integer overflow distortion.
        - Supports track reversal (`reverse`), LFO tremolo (`rate`, `depth`), overdrive (`drive >= 1.0`), bitcrushing and downsampling (`1-16` bits, factor `>= 1`), and slowed+reverb (`speed 0.25-2.0`, `wet 0.0-1.0`).

4. Waveform Synthesizer & MIDI Renderer (`synth` / `midi_render`)
    - Generates pure and modeled audio waveforms from scratch and interprets Standard MIDI Files (`.mid` / `.midi`) into stereo 16-bit PCM audio.
    - Acceptance criteria:
        - Synthesizes `Sine`, `Square`, `Triangle`, `Sawtooth`, `Noise`, `Pluck`, and `FM Piano` voices via a shared `synth_sample()` generator with fade envelopes to avoid clicks and zero memory leaks.
        - Parses Format 0 and Format 1 MIDI files including running status, variable-length quantities, multi-track tempo maps, SMPTE timing, and polyphonic chords.
        - Supports automatic General MIDI program-to-synth mapping (`Auto GM+Drums`) or a single manual synth voice, synthesizes percussion on channel 10 (kick, snare/clap, hi-hats, cymbals, toms), applies stereo panning, and peak-normalizes output to avoid clipping.

## Dependencies

- GCC (with `-std=c11`, `-Wall`, `-Wextra`)
- Make
- Standard C Math Library (`-lm`)
- POSIX-compatible OS (uses `<termios.h>`, `<dirent.h>`, `fork`/`exec`, and `clock_gettime`)
- `ffmpeg` and `ffprobe` (optional, for compressed audio import/export and external duration detection)
- `ffplay` or `aplay` (optional, for background audio playback preview)

## Build Instructions

1. Clone the repository:
```bash
git clone <repository-url>
cd wav-editor
```

2. Build the project:
```bash
make build
```

3. Run tests:
```bash
make test
```

## Usage Examples

```bash
# Launch the interactive TUI studio
./wavtool

# Run CLI commands when arguments are passed
./wavtool info track.wav
```
