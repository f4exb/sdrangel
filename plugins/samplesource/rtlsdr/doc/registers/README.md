# RTL-SDR register reference

Machine-readable reference data lives in `rtl2832u.json` and `r820t2.json`. These files are reference metadata only and are not loaded by the RTL-SDR device plugin.

The files are embedded in the optional **RTL-SDR Device Registers** feature plugin for browsing.

## RTL2832U

RTL2832U demodulator/main-chip register reference (demodulator pages 0-4). Compiled from the Realtek RTL2832U datasheet Rev. 1.4, librtlsdr driver use, the Linux rtl2832 DVB-T regmap, and bench observations on a Nooelec NESDR SMArt v5 / R820T. This file is reference metadata only; it is not read by the RTL-SDR device plugin.

Risk note: Writing undocumented or driver-managed bits can disrupt streaming. In particular page 1 0x02/0x03 (DVBT_AGC_TARG_VAL) wedged the USB stream when written while streaming on bench hardware; only test offline with a power-cycle recovery path.

| Page | Register | Title | Access | Fields |
|---:|---|---|---|---:|
| 0 | 0:0x06 | ADC IQ path swap | RW | 1 |
| 0 | 0:0x07 | MPEG I/O option 1:0 | RO | 0 |
| 0 | 0:0x08 | ADC enables | RW | 2 |
| 0 | 0:0x09 | ADC reference / input values | RO | 0 |
| 0 | 0:0x0A | MPEG parallel interface | RO | 0 |
| 0 | 0:0x0D | TP_CK0 clock output (driver init) | RW | 0 |
| 0 | 0:0x0E | AGC pin polarity | RW | 2 |
| 0 | 0:0x10 | GPIO output | RO | 0 |
| 0 | 0:0x11 | AD7 setting | RO | 0 |
| 0 | 0:0x13 | 4 ms selector | RO | 0 |
| 0 | 0:0x19 | SDR mode / stream enable / DAGC bit 5 | RW | 3 |
| 0 | 0:0x21 | PIP enable | RO | 0 |
| 0 | 0:0x61 | PID filter control | RW | 3 |
| 0 | 0:0x62 | PID filter enable 0..7 | RW | 1 |
| 0 | 0:0x63 | PID filter enable 8..15 | RW | 1 |
| 0 | 0:0x64 | PID filter enable 16..23 | RW | 1 |
| 0 | 0:0x65 | PID filter enable 24..31 | RW | 1 |
| 0 | 0:0x66 | PID0 VALUE (BYTE 0X66) | RW | 0 |
| 0 | 0:0x67 | PID0 VALUE (BYTE 0X67) | RW | 0 |
| 0 | 0:0x68 | PID1 VALUE (BYTE 0X68) | RW | 0 |
| 0 | 0:0x69 | PID1 VALUE (BYTE 0X69) | RW | 0 |
| 0 | 0:0x6A | PID2 VALUE (BYTE 0X6A) | RW | 0 |
| 0 | 0:0x6B | PID2 VALUE (BYTE 0X6B) | RW | 0 |
| 0 | 0:0x6C | PID3 VALUE (BYTE 0X6C) | RW | 0 |
| 0 | 0:0x6D | PID3 VALUE (BYTE 0X6D) | RW | 0 |
| 0 | 0:0x6E | PID4 VALUE (BYTE 0X6E) | RW | 0 |
| 0 | 0:0x6F | PID4 VALUE (BYTE 0X6F) | RW | 0 |
| 0 | 0:0x70 | PID5 VALUE (BYTE 0X70) | RW | 0 |
| 0 | 0:0x71 | PID5 VALUE (BYTE 0X71) | RW | 0 |
| 0 | 0:0x72 | PID6 VALUE (BYTE 0X72) | RW | 0 |
| 0 | 0:0x73 | PID6 VALUE (BYTE 0X73) | RW | 0 |
| 0 | 0:0x74 | PID7 VALUE (BYTE 0X74) | RW | 0 |
| 0 | 0:0x75 | PID7 VALUE (BYTE 0X75) | RW | 0 |
| 0 | 0:0x76 | PID8 VALUE (BYTE 0X76) | RW | 0 |
| 0 | 0:0x77 | PID8 VALUE (BYTE 0X77) | RW | 0 |
| 0 | 0:0x78 | PID9 VALUE (BYTE 0X78) | RW | 0 |
| 0 | 0:0x79 | PID9 VALUE (BYTE 0X79) | RW | 0 |
| 0 | 0:0x7A | PID10 VALUE (BYTE 0X7A) | RW | 0 |
| 0 | 0:0x7B | PID10 VALUE (BYTE 0X7B) | RW | 0 |
| 0 | 0:0x7C | PID11 VALUE (BYTE 0X7C) | RW | 0 |
| 0 | 0:0x7D | PID11 VALUE (BYTE 0X7D) | RW | 0 |
| 0 | 0:0x7E | PID12 VALUE (BYTE 0X7E) | RW | 0 |
| 0 | 0:0x7F | PID12 VALUE (BYTE 0X7F) | RW | 0 |
| 0 | 0:0x80 | PID13 VALUE (BYTE 0X80) | RW | 0 |
| 0 | 0:0x81 | PID13 VALUE (BYTE 0X81) | RW | 0 |
| 0 | 0:0x82 | PID14 VALUE (BYTE 0X82) | RW | 0 |
| 0 | 0:0x83 | PID14 VALUE (BYTE 0X83) | RW | 0 |
| 0 | 0:0x84 | PID15 VALUE (BYTE 0X84) | RW | 0 |
| 0 | 0:0x85 | PID15 VALUE (BYTE 0X85) | RW | 0 |
| 0 | 0:0x86 | PID16 VALUE (BYTE 0X86) | RW | 0 |
| 0 | 0:0x87 | PID16 VALUE (BYTE 0X87) | RW | 0 |
| 0 | 0:0x88 | PID17 VALUE (BYTE 0X88) | RW | 0 |
| 0 | 0:0x89 | PID17 VALUE (BYTE 0X89) | RW | 0 |
| 0 | 0:0x8A | PID18 VALUE (BYTE 0X8A) | RW | 0 |
| 0 | 0:0x8B | PID18 VALUE (BYTE 0X8B) | RW | 0 |
| 0 | 0:0x8C | PID19 VALUE (BYTE 0X8C) | RW | 0 |
| 0 | 0:0x8D | PID19 VALUE (BYTE 0X8D) | RW | 0 |
| 0 | 0:0x8E | PID20 VALUE (BYTE 0X8E) | RW | 0 |
| 0 | 0:0x8F | PID20 VALUE (BYTE 0X8F) | RW | 0 |
| 0 | 0:0x90 | PID21 VALUE (BYTE 0X90) | RW | 0 |
| 0 | 0:0x91 | PID21 VALUE (BYTE 0X91) | RW | 0 |
| 0 | 0:0x92 | PID22 VALUE (BYTE 0X92) | RW | 0 |
| 0 | 0:0x93 | PID22 VALUE (BYTE 0X93) | RW | 0 |
| 0 | 0:0x94 | PID23 VALUE (BYTE 0X94) | RW | 0 |
| 0 | 0:0x95 | PID23 VALUE (BYTE 0X95) | RW | 0 |
| 0 | 0:0x96 | PID24 VALUE (BYTE 0X96) | RW | 0 |
| 0 | 0:0x97 | PID24 VALUE (BYTE 0X97) | RW | 0 |
| 0 | 0:0x98 | PID25 VALUE (BYTE 0X98) | RW | 0 |
| 0 | 0:0x99 | PID25 VALUE (BYTE 0X99) | RW | 0 |
| 0 | 0:0x9A | PID26 VALUE (BYTE 0X9A) | RW | 0 |
| 0 | 0:0x9B | PID26 VALUE (BYTE 0X9B) | RW | 0 |
| 0 | 0:0x9C | PID27 VALUE (BYTE 0X9C) | RW | 0 |
| 0 | 0:0x9D | PID27 VALUE (BYTE 0X9D) | RW | 0 |
| 0 | 0:0x9E | PID28 VALUE (BYTE 0X9E) | RW | 0 |
| 0 | 0:0x9F | PID28 VALUE (BYTE 0X9F) | RW | 0 |
| 0 | 0:0xA0 | PID29 VALUE (BYTE 0XA0) | RW | 0 |
| 0 | 0:0xA1 | PID29 VALUE (BYTE 0XA1) | RW | 0 |
| 0 | 0:0xA2 | PID30 VALUE (BYTE 0XA2) | RW | 0 |
| 0 | 0:0xA3 | PID30 VALUE (BYTE 0XA3) | RW | 0 |
| 0 | 0:0xA4 | PID31 VALUE (BYTE 0XA4) | RW | 0 |
| 0 | 0:0xA5 | PID31 VALUE (BYTE 0XA5) | RW | 0 |
| 0 | 0:0xB7 | MPEG valid/error/sync/clock output (PIP) | RO | 0 |
| 0 | 0:0xB9 | MPEG valid/error/sync/clock output (PID) | RO | 0 |
| 1 | 1:0x01 | I2C repeater / soft reset | RW | 1 |
| 1 | 1:0x02 | AGC target value bit 0 (undocumented) | RO | 1 |
| 1 | 1:0x03 | AGC target value bits 8:1 (undocumented) | RO | 1 |
| 1 | 1:0x04 | AAGC control | RW | 4 |
| 1 | 1:0x05 | AAGC loop gain high bit | RW | 1 |
| 1 | 1:0x06 | AAGC take-over point 1 | RW | 1 |
| 1 | 1:0x07 | AAGC RF degrade ratio 2 | RW | 1 |
| 1 | 1:0x08 | IF AAGC minimum | RW | 1 |
| 1 | 1:0x09 | IF AAGC maximum | RW | 1 |
| 1 | 1:0x0A | RF AAGC minimum | RW | 1 |
| 1 | 1:0x0B | RF AAGC maximum | RW | 1 |
| 1 | 1:0x0C | IF AGC manual value high | RW | 2 |
| 1 | 1:0x0D | IF AGC manual value low | RW | 1 |
| 1 | 1:0x0E | RF AGC manual value high | RW | 2 |
| 1 | 1:0x0F | RF AGC manual value low | RW | 1 |
| 1 | 1:0x11 | Digital AGC enable | RW | 1 |
| 1 | 1:0x12 | DAGC target value (undocumented) | RW | 1 |
| 1 | 1:0x15 | DDC spectrum / adjacent channel / sync | RW | 3 |
| 1 | 1:0x16 | Pre-set carrier offset (high) | RW | 1 |
| 1 | 1:0x17 | Pre-set carrier offset (mid) | RW | 1 |
| 1 | 1:0x18 | Pre-set carrier offset (low) | RW | 1 |
| 1 | 1:0x19 | IF NCO / pre-set IF frequency (high) | RW | 1 |
| 1 | 1:0x1A | IF NCO / pre-set IF frequency (mid) | RW | 1 |
| 1 | 1:0x1B | IF NCO / pre-set IF frequency (low) | RW | 1 |
| 1 | 1:0x1C | IF FIR tap 0 (signed int8) | RW | 1 |
| 1 | 1:0x1D | IF FIR tap 1 (signed int8) | RW | 1 |
| 1 | 1:0x1E | IF FIR tap 2 (signed int8) | RW | 1 |
| 1 | 1:0x1F | IF FIR tap 3 (signed int8) | RW | 1 |
| 1 | 1:0x20 | IF FIR tap 4 (signed int8) | RW | 1 |
| 1 | 1:0x21 | IF FIR tap 5 (signed int8) | RW | 1 |
| 1 | 1:0x22 | IF FIR tap 6 (signed int8) | RW | 1 |
| 1 | 1:0x23 | IF FIR tap 7 (signed int8) | RW | 1 |
| 1 | 1:0x24 | IF FIR taps 8/9 packed byte 0 | RW | 0 |
| 1 | 1:0x25 | IF FIR taps 8/9 packed byte 1 | RW | 0 |
| 1 | 1:0x26 | IF FIR taps 8/9 packed byte 2 | RW | 0 |
| 1 | 1:0x27 | IF FIR taps 10/11 packed byte 0 | RW | 0 |
| 1 | 1:0x28 | IF FIR taps 10/11 packed byte 1 | RW | 0 |
| 1 | 1:0x29 | IF FIR taps 10/11 packed byte 2 | RW | 0 |
| 1 | 1:0x2A | IF FIR taps 12/13 packed byte 0 | RW | 0 |
| 1 | 1:0x2B | IF FIR taps 12/13 packed byte 1 | RW | 0 |
| 1 | 1:0x2C | IF FIR taps 12/13 packed byte 2 | RW | 0 |
| 1 | 1:0x2D | IF FIR taps 14/15 packed byte 0 | RW | 0 |
| 1 | 1:0x2E | IF FIR taps 14/15 packed byte 1 | RW | 0 |
| 1 | 1:0x2F | IF FIR taps 14/15 packed byte 2 | RW | 0 |
| 1 | 1:0x3E | Sampling freq sync / ppm offset (high) | RW | 2 |
| 1 | 1:0x3F | Sampling freq ppm offset (low) | RW | 1 |
| 1 | 1:0x40 | Co-channel interference rejection | RW | 1 |
| 1 | 1:0x5D | Impulse noise cancellation enable | RW | 1 |
| 1 | 1:0x5E | Impulse noise counter reset | RW | 1 |
| 1 | 1:0x5F | FFT mode detection | RW | 2 |
| 1 | 1:0x61 | CACQ notch enable | RO | 0 |
| 1 | 1:0x64 | KB parameters 1/2 | RO | 0 |
| 1 | 1:0x65 | KB parameter 3 | RO | 0 |
| 1 | 1:0x66 | IQ gain mismatch estimate (byte 0x66) | RO | 0 |
| 1 | 1:0x67 | IQ gain mismatch estimate (byte 0x67) | RO | 0 |
| 1 | 1:0x68 | IQ sine mismatch estimate (byte 0x68) | RO | 0 |
| 1 | 1:0x69 | IQ sine mismatch estimate (byte 0x69) | RO | 0 |
| 1 | 1:0x6F | Timing tracker KS P2 | RO | 0 |
| 1 | 1:0x70 | Timing tracker KS I2 | RO | 0 |
| 1 | 1:0x72 | Timing threshold set 2 | RO | 0 |
| 1 | 1:0x73 | Carrier tracker KC P2 | RO | 0 |
| 1 | 1:0x75 | Carrier tracker KC I2 | RO | 0 |
| 1 | 1:0x76 | Carrier threshold set 2 | RO | 0 |
| 1 | 1:0x7B | MPEG clock out / sync duration | RO | 0 |
| 1 | 1:0x7C | MPEG error/sync/valid/serial output | RO | 0 |
| 1 | 1:0x7D | Clock divider phase | RO | 0 |
| 1 | 1:0x88 | Wait time minimum 8K | RO | 0 |
| 1 | 1:0x8F | BER fail threshold | RO | 0 |
| 1 | 1:0x93 | FSM state hold 0 (driver init) | RW | 0 |
| 1 | 1:0x94 | FSM state hold 1 (driver init) | RW | 0 |
| 1 | 1:0x95 | MGD threshold 0 | RO | 0 |
| 1 | 1:0x96 | MGD threshold 1 | RO | 0 |
| 1 | 1:0x97 | MGD threshold 2 | RO | 0 |
| 1 | 1:0x98 | MGD threshold 3 | RO | 0 |
| 1 | 1:0x99 | MGD threshold 4 | RO | 0 |
| 1 | 1:0x9A | MGD threshold 5 | RO | 0 |
| 1 | 1:0x9B | MGD threshold 6 | RO | 0 |
| 1 | 1:0x9C | MGD threshold 7 | RO | 0 |
| 1 | 1:0x9D | CFO ratio / timing recovery (0x9D) | RW | 0 |
| 1 | 1:0x9E | CFO ratio / timing recovery (0x9E) | RW | 0 |
| 1 | 1:0x9F | Resampler / CFO ratio high | RW | 0 |
| 1 | 1:0xA0 | Resampler ratio byte 0xA0 | RW | 0 |
| 1 | 1:0xA1 | Resampler ratio byte 0xA1 | RW | 0 |
| 1 | 1:0xA2 | Resampler ratio byte 0xA2 | RW | 0 |
| 1 | 1:0xA6 | Enable blank tracking | RO | 0 |
| 1 | 1:0xB1 | Zero-IF / DC / IQ compensation | RW | 4 |
| 1 | 1:0xC7 | AAGC loop gain while unlocked | RW | 1 |
| 1 | 1:0xC8 | AAGC loop gain with interference | RW | 1 |
| 1 | 1:0xC9 | AAGC take-over point 2 | RW | 1 |
| 1 | 1:0xCA | AAGC take-over point 3 | RW | 1 |
| 1 | 1:0xCB | AAGC RF degrade ratio 1 | RW | 1 |
| 1 | 1:0xCD | AAGC RF degrade ratio 3 | RW | 1 |
| 1 | 1:0xCE | AAGC RF degrade ratio 4 | RW | 1 |
| 1 | 1:0xD7 | AGC PGA enable | RO | 0 |
| 1 | 1:0xD8 | Interpolation counter length | RO | 0 |
| 1 | 1:0xD9 | Lock-up threshold | RO | 0 |
| 1 | 1:0xDB | Lock-down threshold | RO | 0 |
| 1 | 1:0xDD | Threshold up 1 | RO | 0 |
| 1 | 1:0xDE | Threshold down 1 | RO | 0 |
| 1 | 1:0xE5 | GI PGA enable | RO | 0 |
| 1 | 1:0xE6 | GI PGA state | RO | 0 |
| 2 | 2:0x92 | Scale1 calibration B92 | RO | 0 |
| 2 | 2:0x93 | Scale1 calibration B93 | RO | 0 |
| 2 | 2:0xA7 | Scale1 calibration BA7 | RO | 0 |
| 2 | 2:0xA9 | Scale1 calibration BA9 | RO | 0 |
| 2 | 2:0xAA | Scale1 calibration BAA | RO | 0 |
| 2 | 2:0xAB | Scale1 calibration BAB | RO | 0 |
| 2 | 2:0xAC | Scale1 calibration BAC | RO | 0 |
| 2 | 2:0xAD | CR step12 | RO | 0 |
| 2 | 2:0xB0 | Scale1 calibration BB0 | RO | 0 |
| 2 | 2:0xB1 | Scale1 calibration BB1 | RO | 0 |
| 3 | 3:0x01 | RSSI reading (read-only) | RO | 0 |
| 3 | 3:0x05 | DAGC gain value (read-only) | RO | 1 |
| 3 | 3:0x12 | ACI detection indicator (read-only) | RO | 0 |
| 3 | 3:0x18 | Sampling-frequency offset (byte 0x18) | RO | 0 |
| 3 | 3:0x19 | Sampling-frequency offset (byte 0x19) | RO | 0 |
| 3 | 3:0x28 | Impulse-noise event count (byte 0x28) | RO | 0 |
| 3 | 3:0x29 | Impulse-noise event count (byte 0x29) | RO | 0 |
| 3 | 3:0x3C | Constellation / hierarchy (read-only) | RO | 0 |
| 3 | 3:0x3D | Code rate LP/HP (read-only) | RO | 0 |
| 3 | 3:0x4E | RSD BER estimate (read-only) | RO | 0 |
| 3 | 3:0x50 | AAGC lock status (read-only) | RO | 1 |
| 3 | 3:0x51 | Detected FFT mode/GI (read-only) | RO | 2 |
| 3 | 3:0x59 | IF AAGC value (byte 0x59, high) | RO | 1 |
| 3 | 3:0x5A | IF AAGC value (byte 0x5A, low) | RO | 1 |
| 3 | 3:0x5B | RF AAGC value (byte 0x5B, high) | RO | 1 |
| 3 | 3:0x5C | RF AAGC value (byte 0x5C, low) | RO | 1 |
| 3 | 3:0x5F | Carrier-frequency offset (byte 0x5F) | RO | 0 |
| 3 | 3:0x60 | Carrier-frequency offset (byte 0x60) | RO | 0 |
| 3 | 3:0x61 | Carrier-frequency offset (byte 0x61) | RO | 0 |
| 4 | 4:0x0C | CE estimate EVM (read-only) | RO | 0 |

## R820T2/R828D

Rafael Micro R820T2/R828D tuner register reference (R00-R1F). Compiled from the R820T2 Register Description Table 1-2/1-3 (registers R5..R31), the R860 datasheet register matrix, old-dab/rtl-sdr register-list comments, named bits used by librtlsdr/RTL-SDR Blog, and bits verified on hardware. This file is reference metadata only; it is not read by the RTL-SDR device plugin.

| Register | Title | Access | Fields |
|---|---|---|---:|
| R00 (0x00) | Chip ID | read-only | 1 |
| R01 (0x01) | Detector 3 reading / ADC3 | read-only | 3 |
| R02 (0x02) | PLL status / VCO indicator | read-only | 3 |
| R03 (0x03) | RF indicator / AGC gain readback | read-only | 2 |
| R04 (0x04) | VCO fine tune / filter cal code | read-only | 2 |
| R05 (0x05) | LNA gain/mode, loop-through | read-write | 4 |
| R06 (0x06) | Power detectors, filter 3/6 dB, LNA power | read-write | 7 |
| R07 (0x07) | Mixer power/gain | read-write | 5 |
| R08 (0x08) | Mixer buffer + image gain IMR_G | read-write | 3 |
| R09 (0x09) | IF filter + image phase IMR_P | read-write | 3 |
| R10 (0x0A) | Channel filter power/Q/fine tune | read-write | 4 |
| R11 (0x0B) | Filter coarse BW, calibration trigger, HPF | read-write | 3 |
| R12 (0x0C) | Detector ADC (SW_ADC), VGA power/mode/code | read-write | 4 |
| R13 (0x0D) | LNA AGC thresholds | read-write | 2 |
| R14 (0x0E) | Mixer AGC thresholds | read-write | 2 |
| R15 (0x0F) | Clocks, filter extension, cal clock | read-write | 5 |
| R16 (0x10) | PLL prescaler / crystal | write-only | 4 |
| R17 (0x11) | PLL analog LDO / charge pump / bias | write-only | 4 |
| R18 (0x12) | VCO bias / dither / fractional-N | write-only | 3 |
| R19 (0x13) | VCO manual DAC / tag | write-only | 2 |
| R20 (0x14) | PLL integer divider | write-only | 2 |
| R21 (0x15) | PLL fractional divider low | write-only | 1 |
| R22 (0x16) | PLL fractional divider high | write-only | 1 |
| R23 (0x17) | PLL digital LDO / IQ generator / notch | write-only | 5 |
| R24 (0x18) | Ring oscillator | write-only | 5 |
| R25 (0x19) | RF filter power / bias / AGC pin | write-only | 5 |
| R26 (0x1A) | Tracking filter / AGC clock / RF band | write-only | 5 |
| R27 (0x1B) | Tracking filter corners | write-only | 2 |
| R28 (0x1C) | PDET3 gain / detector mode | write-only | 5 |
| R29 (0x1D) | PDET1/PDET2 gain / detector BW | write-only | 3 |
| R30 (0x1E) | PDET clock / filter ext / SW_PDECT | write-only | 3 |
| R31 (0x1F) | Loop-through attenuation / ring level | write-only | 2 |

## RTL2832U packed AGC field API (`rtlAgc`)

| Key | Page | Reg | Bits | Width | Signed | Range | Default |
|---|---:|---|---|---:|---|---|---:|
| polar_rf_agc | 0 | 0x0E | 1:+1 | 1 | False | 0..1 | 0 |
| polar_if_agc | 0 | 0x0E | 0:+1 | 1 | False | 0..1 | 0 |
| loop_gain2_lo | 1 | 0x04 | 1:+4 | 4 | False | 0..15 | 0 |
| aagc_hold | 1 | 0x04 | 5:+1 | 1 | False | 0..1 | 0 |
| en_rf_agc | 1 | 0x04 | 6:+1 | 1 | False | 0..1 | 1 |
| en_if_agc | 1 | 0x04 | 7:+1 | 1 | False | 0..1 | 1 |
| loop_gain2_hi | 1 | 0x05 | 7:+1 | 1 | False | 0..1 | 1 |
| loop_gain1 | 1 | 0xC7 | 1:+5 | 5 | False | 0..31 | 0xc |
| loop_gain3 | 1 | 0xC8 | 0:+5 | 5 | False | 0..31 | 0x1a |
| vtop1 | 1 | 0x06 | 0:+6 | 6 | False | 0..63 | 0x10 |
| vtop2 | 1 | 0xC9 | 0:+6 | 6 | False | 0..63 | 0x30 |
| vtop3 | 1 | 0xCA | 0:+6 | 6 | False | 0..63 | 0x28 |
| krf1 | 1 | 0xCB | 0:+8 | 8 | False | 0..255 | 2 |
| krf2 | 1 | 0x07 | 0:+8 | 8 | False | 0..255 | 0xf |
| krf3 | 1 | 0xCD | 0:+8 | 8 | False | 0..255 | 0x20 |
| krf4 | 1 | 0xCE | 0:+8 | 8 | False | 0..255 | 0x30 |
| if_agc_min | 1 | 0x08 | 0:+8 | 8 | True | -128..127 |  |
| if_agc_max | 1 | 0x09 | 0:+8 | 8 | True | -128..127 | 0x7f |
| rf_agc_min | 1 | 0x0A | 0:+8 | 8 | True | -128..127 |  |
| rf_agc_max | 1 | 0x0B | 0:+8 | 8 | True | -128..127 | 0x7f |
| en_dagc | 1 | 0x11 | 0:+1 | 1 | False | 0..1 | 1 |
| p0_19 | 0 | 0x19 | 0:+8 | 8 | False | 0..255 | 5 |
| p0_08 | 0 | 0x08 | 0:+8 | 8 | False | 0..255 | 0x4d |
| p1_b1 | 1 | 0xB1 | 0:+8 | 8 | False | 0..255 | 0x1a |
| if_agc_man | 1 | 0x0C | 6:+1 | 1 | False | 0..1 | 0 |
| if_agc_man_hi | 1 | 0x0C | 0:+6 | 6 | False | 0..63 | 0 |
| if_agc_man_lo | 1 | 0x0D | 0:+8 | 8 | False | 0..255 | 0 |
| rf_agc_man | 1 | 0x0E | 6:+1 | 1 | False | 0..1 | 0 |
| rf_agc_man_hi | 1 | 0x0E | 0:+6 | 6 | False | 0..63 | 0 |
| rf_agc_man_lo | 1 | 0x0F | 0:+8 | 8 | False | 0..255 | 0 |
