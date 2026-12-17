# BFM Lissajous

A stereo/quadrature Lissajous (vectorscope) display for the audio output of a **BFM Demodulator** channel.

## Modes

- **L / R**: X is the left audio channel, Y is the right audio channel (classic stereo vectorscope).
- **90° Hilbert**: X is the mono mid signal `(L+R)/2`, Y is the same signal shifted 90° in phase by a constant-phase 2049-tap windowed Hilbert FIR over the audio band. A pure tone therefore traces a circle/ellipse; the display shows the phase relationship of the audio content independently of pitch.

## Controls

- **BFM**: selects which BFM demodulator channel on the device set(s) feeds the display.
- **Mode**: L / R or 90° Hilbert.
- **Zoom**: magnifies the trace (0.25× to 8×). Mouse wheel or a two-finger drag on the scope canvas also zooms.
- **Persist**: trace persistence / fade time in milliseconds (20–2000; default 250 ms).

The display uses an OpenGL accumulation framebuffer with frame-by-frame fade and consumes the BFM demodulator's existing `demod` data pipe (interleaved left/right 16-bit audio). It does not change the demodulator's audio settings.
