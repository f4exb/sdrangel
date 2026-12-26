# SM5BSZ / Linrad hardware findings — working summary

Sources: Leif Åsbrink (SM5BSZ), *LINRAD VIDEOS* index
(http://sm5bsz.com/linuxdsp/videos.htm, April 22 2025), *RTL-SDR with Linrad under Linux*
(https://sm5bsz.com/linuxdsp/hware/rtlsdr/rtlsdr-03.40.htm, July 3 2012), and the
rtl-sdr.com summary of the FM-band comparison videos
(https://www.rtl-sdr.com/comparison-several-sdrs-degradation-broadcast-fm-frequencies/).

This is a working summary of the findings most relevant to the SDRangel RTL-SDR fork:
gain distribution, overload/blocking, filtering and AGC. It is not a substitute for
watching the comparison videos.

## 1. Cheap RTL-SDR dongles are surprisingly good, but no dongle is perfect

From the *Several SDRs compared on 88-108 MHz* video description (`many-fm`):

- ELAD FDM-S1, Mirics MSi3101, RTL-SDR with **R820T**, RTL-SDR with **E4000**
  (Osmocom and Linrad sensitivity mode), FunCube Pro+ and PCIe-9842 were compared.
- General conclusion: the **cheap dongles are reasonably good** and it is useful to
  have several different types; when one fails another may be fine.
- **None of them is perfect.** Different designs trade sensitivity, spurs, blocking
  and dynamic range against each other.

From *rtlsdr with SDR# and Linrad* (`donglecmp2`):

- E4000, R820T and FC0013 differ a little in sensitivity and **significantly in
  spurious responses**.
- Linrad's **linearity mode** has an advantage over original Osmocom mode **because of
  a different gain distribution**.
- E4000 **sensitivity mode** requires an external filter, but gives a lower noise
  floor for close-range work.

### Airspy HF+ Discovery vs RTL-SDR

Leif's comparisons place the **Airspy HF+ Discovery** at very high standards across
the board on its bands: sensitivity, blocking/dynamic range and selectivity are in a
different class from an 8-bit RTL-SDR. The trade-off is coverage: the HF+ Discovery
is an HF/VHF receiver with banded coverage, while an RTL-SDR (R820T/R828D) tunes a
much wider continuous range up into UHF (roughly 24–1766 MHz) for a fraction of the
price. They solve different problems: HF+ Discovery for high-dynamic-range HF/VHF
work, RTL-SDR for wideband VHF/UHF coverage and experimentation.

## 2. Gain distribution has a real effect on overload and noise figure

The 2012 Linux/Linrad RTL-SDR page (E4000-era hardware) states:

- Original Osmocom software under Windows: noise figure **19 dB** on 144 MHz, MDS
  **−128 dBm** in 500 Hz, 3 dB compression at **−69 dBm** with a signal in the
  passband; measured spacing from MDS to 3 dB compression only **59 dB**. The cause
  was an **AGC inside the RTL2832 chip**.
- Linrad's gain control went from about −30 to +18 dB in nominal 3 dB steps; actual
  gain steps varied 0–5 dB across **six different points in the signal path**.
- Measured dongle #1 (144 MHz) at +18 dB gain: NF **7.0 dB**, MDS **−140 dBm**,
  saturation **−66.2 dBm**, range **73.8 dB**. At 0 dB gain: NF about **19 dB**,
  saturation about **−47.2 dBm**. Sensitivity and overload are directly linked to
  gain distribution.
- Leif's modified rtlsdr driver for Linrad **disables the RTL2832 AGC** and uses the
  tuner's separate gain controls to **optimise noise figure at high gain and dynamic
  range at low gain**.

This is the hardware/measurement background for why the plugin should not commit to
one forced gain distribution: LNA-first, VGA-first and balanced allocations optimise
different things (NF vs overload headroom vs intermod/blocking behaviour).

## 3. Overload, blocking and intermodulation are the limiting issues

From the comparison videos listed on the SM5BSZ video page:

- *Compare tuners wide* (`SDRcompareTunersWide`): tuner-based SDRs (RTL-SDR,
  BladeRF, Airspy, SDRplay and others) are **not designed for very large dynamic
  range within their IF filter passband**. As wideband receivers with strong and
  weak signals in the same passband, their performance is mediocre.
- *Compare tuners narrow* (`SDRcompareTunersNarrow`): tuner comparison for
  interfering signals inside the visible passband, e.g. 144 MHz with a suitable
  filter between antenna and tuner.
- *SDR on 88-108 FM* parts 1–3 (`SDR on 88-108 FM part1/2/3`):
  - part 1: blocking and reciprocal mixing;
  - part 2: intermodulation at low signal levels;
  - part 3: intermodulation at normal signal levels.
- Even with very good tuner chips, strong nearby signals degrade reception through
  blocking/compression/intermod before the desired weak signal is lost in noise.
  This is the same failure mode as a strong local 40 m station overloading a simple
  diode-mixer receiver; an ADC-level AGC or clip meter cannot detect it before
  front-end intermodulation occurs.

The rtl-sdr.com summary of the FM-band comparison describes the test method:
tune to an FM broadcast frequency, inject a strong carrier at **500 kHz, 1 MHz,
2 MHz and 5 MHz** offsets, and increase it until reception degrades. Results are
shown with a higher gain and with a lower but barely copyable gain; gain setting
changes the result.

## 4. Filtering and front-end selectivity matter as much as AGC

- *The IF filter in R820T* (`R820T with IF filtering`): setting a **narrow IF filter**
  improved RTL-SDR dongles as FM receivers by **30 dB and more**. This is one of the
  largest single improvements reported in the R820T work.
- The 2012 E4000 page notes: aliasing can be a problem; a **narrow filter at the
  dongle input** may be required. Audio harmonics and LO spurs exist; with strong
  signals, mixer/LO spurs and IM2/IM3 products appear.
- Tuner-based SDRs need external band-pass/preselector filtering for strong-signal
  environments; low IF bandwidth and front-end attenuation/filtering are the
  practical defence against the overload that SAGC cannot see.

## 5. Quantisation, aliasing and spurious responses

- RTL-SDR is an 8-bit system. An ideal 8-bit ADC has ~50 dB SNR; with the 2 MHz
  bandwidth and a 500 Hz measurement bandwidth, Leif's 2012 measurement was about
  6 dB below the theoretical limit.
- Very low-level signals can show quantisation gain/step artefacts, but these are
  academic when gain is set properly.
- LO spurs, harmonic spurs, reciprocal mixing and aliasing are part of the design
  trade-off; they differ significantly between tuner chips.

## 6. Practical conclusions for this SDRangel RTL-SDR fork

1. There is no single universally right gain distribution. Keep the allocation policy
   explicit and selectable:
   - **Equal percentage** / balanced (current preferred safe default for normal
     listening, gives all three stages comparable percentages),
   - **LNA-first** (best weak-signal noise figure; measured best for ADS-B),
   - **VGA-first** (maximum front-end headroom),
   - plus the other stage-priority permutations and cap/equal-dB variants if exposed.
2. SAGC based on ADC level/clipping cannot replace front-end overload protection.
   A balanced or front-end-backed-off distribution is needed; hardware LNA/MIX AGC
   thresholds remain the tuner's true front-end overload protection.
3. Narrow IF filtering and external preselection are crucial in strong-signal
   environments; R820T IF filter narrowing was worth >30 dB in Leif's FM tests.
4. Test and judge gain/AGC modes with **strong adjacent signals/blockers**, not only
   with a single clean carrier. On a clean 162 MHz NOAA signal most distributions
   converge to the same output; the differences appear with strong nearby signals.

## Video/source map

- Video index: http://sm5bsz.com/linuxdsp/videos.htm
- RTL-SDR/Linrad measurements page: https://sm5bsz.com/linuxdsp/hware/rtlsdr/rtlsdr-03.40.htm
- FM-band comparison summary: https://www.rtl-sdr.com/comparison-several-sdrs-degradation-broadcast-fm-frequencies/
- Key video entries on the index:
  - `many-fm` — several SDRs on 88-108 MHz
  - `donglecmp`, `donglecmp2`, `donglecmp3` — RTL-SDR dongle comparisons
  - `SDRcompareTunersWide`, `SDRcompareTunersNarrow` — tuner dynamic range comparisons
  - `SDR on 88-108 FM part1/2/3` — blocking, reciprocal mixing, IM3
  - `R820T with IF filtering` — narrow IF filter improvement
  - `GainModes` — gain modes in Linrad explained
- The FM comparison summary article notes the key result summaries are at
  **34:20, 1:21:38 and 1:48:30**, with spur performance at **1:45:55** in that video.
