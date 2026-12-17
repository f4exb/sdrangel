# Audio Scope

An audio Lissajous / vectorscope display for demodulator audio. It works with any supported audio-producing channel whose `demod` data pipe carries 16-bit mono or stereo audio (for example BFM, AM, NFM, WFM, SSB in binaural mode, DAB, DSD, M17, SELCAL and WDSP).

## Modes

- **L / R**: X is the left audio channel, Y is the right audio channel (classic stereo vectorscope: stereo balance, separation, phase correlation and mono fold-down behaviour). A mono source is shown as the diagonal X = Y.
- **90° Hilbert**: X is the mono mid signal `(L+R)/2`, Y is the same signal shifted 90° in phase by a constant-phase 2049-tap windowed Hilbert FIR over the audio band. A pure tone therefore traces a circle/ellipse; the display shows the phase relationship of the audio content independently of pitch.

## Controls

- **Audio**: selects the audio source channel on the device set(s) feeding the display.
- **Mode**: L / R or 90° Hilbert.
- **Zoom**: magnifies the trace (0.25× to 8×). Mouse wheel or a two-finger drag on the scope canvas also zooms.
- **Decay**: exponential brightness decay rate λ in s⁻¹ (2–98; default 50). Each trace segment fades continuously to zero; segments are not deleted after a fixed time. 50 s⁻¹ is a 20 ms time constant, comparable to human retinal persistence at laser-show scan rates. Lower values give longer trails; higher values fade faster.
- **Length**: how much audio each trace segment spans, in milliseconds (3–85 ms; default 21 ms).
- **Granularity**: draw one point every N audio samples (1–32; default 1). Higher values produce coarser line segments with fewer vertices per trace.

The display uses an OpenGL accumulation framebuffer. The decay factor is computed from measured frame time (`exp(-λ·Δt)`), so the fade rate is independent of frame rate; drawing is timed at the audio sample rate so bursts from the demodulator still fade smoothly. Each new segment is drawn once and left to decay, and segments that reach zero brightness stay dark. It consumes the selected channel's existing `demod` data pipe (interleaved left/right 16-bit stereo or 16-bit mono audio) and does not change the demodulator's audio settings.
