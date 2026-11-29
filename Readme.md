# WAV Audio Editor & Mini-Synth

A lightweight C command-line application for loading, editing, generating, and saving uncompressed 16-bit PCM `.wav` audio files using only the C standard library. It manipulates raw audio samples directly in memory while automatically maintaining valid RIFF/WAV binary headers.

## Features

1. Trim & Concatenate (`trim` / `merge`)
    - Slices a `.wav` file between two given timestamps (in seconds) or joins two compatible `.wav` files into a single continuous track.
    - Acceptance criteria:
        - Accurately converts start and end timestamps to sample indices and extracts the exact audio segment without altering sample rate or channel count.
        - Concatenates two `.wav` files with matching sample rates and channel counts, updating the RIFF and `data` chunk sizes in the output header so the resulting file plays cleanly in standard media players.
        - Validates input headers and returns a clear error message on invalid timestamps or mismatched audio formats.

2. Volume Scaling & Linear Fade Envelope (`volume` / `fade`)
    - Adjusts the overall amplitude of an audio track and applies smooth linear fade-in and fade-out transitions over a specified duration.
    - Acceptance criteria:
        - Scales all `int16_t` samples by the requested gain factor while clamping values to `[-32768, 32767]` to prevent integer overflow distortion.
        - Applies a linear ramp from `0.0` to `1.0` over the first `N` seconds for fade-in and `1.0` to `0.0` over the final `N` seconds for fade-out without modifying samples outside the fade window.

3. Circular-Buffer Echo & Waveform Synthesizer (`echo` / `synth`)
    - Applies a configurable delay/echo effect to an existing track and generates pure audio waveforms (sine, square, triangle) from a target frequency and duration.
    - Acceptance criteria:
        - Implements a dynamically allocated circular buffer to mix delayed samples (`delay_ms` and `decay` factor) back into the signal while clamping output values to 16-bit limits.
        - Synthesizes valid 16-bit PCM `.wav` files for `sine`, `square`, and `triangle` waveforms at a given frequency (Hz) and duration (seconds) with zero memory leaks.

## Dependencies

- GCC
- Make
- Standard C Math Library (`-lm`)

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
./program_name [arguments]
```
