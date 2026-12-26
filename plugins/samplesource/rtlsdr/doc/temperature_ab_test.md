# RTL-SDR thermal observation and temperature-probe A/B test plan

Date: 2026-12-21
Hardware: Nooelec NESDR SMArt v5 (R820T, serial 09574439)
Software: installed SDRangel in `C:\Program Files\SDRangel\bin`
- Fixed build (final installed pair): `rtlsdr.dll` SHA-256 `7336E1F98CB3E17564BA4755E8FE6E8C14CE0AD032D2448FB7DCFCBEB7460179`,
  `plugins\inputrtlsdr.dll` SHA-256 `1F3D0BF9036B21B20BF7B9ADED68DFE94141C14364AE45BFE5F28922F2367DDD`.
  The field observation started on the 10:10 pair (`rtlsdr.dll` `960212E094200AE223B2DCA69D9C20BAEA0F288AF5C082B5E6D35F2C9F5C6FFF`,
  `plugins\inputrtlsdr.dll` `7FB5D2F1D31A7675954C7BE1D6D353CEDE5CB5BF92088CE8257F9B56F22EBCFD`); the later
  teardown/async-reap/clip-guard/UI fixes changed inputrtlsdr to `1F3D0BF9...` and rtlsdr to `7336E1F9...` without changing RF/gain code.
- Pre-fix comparison build: `rtlsdr.dll` SHA-256 `234933402CEAFF15040301D5CAF829DC30C1C1701DBF26676952A071AF9965C9`,
  `plugins\inputrtlsdr.dll` SHA-256 `B78996917444117B906275CBA98B725523D8A975104D50C3A6C5BC048385A248`.

## Field observation (qualitative, no probe fitted yet)

After the final fix was installed at 10:10 local time, SDRangel ran continuously for several
hours on ADS-B (1090 MHz, 2.4 MS/s, SAGC ADS-B clip-guard profile, same enclosure and USB
port). The user initially reported the dongle still felt only warm rather than reaching its
previous high peak, but later reported flu-like symptoms and said their heat perception is
flawed. This touch observation is therefore **unreliable and is not evidence of a thermal
improvement**. No temperature probe or logged ambient was used; the thermal benefit remains
an unverified hypothesis pending the objective A/B test below.

Subsequent field report after the teardown crash fixes: the user reported the
device was **not "too hot to touch"** as it usually became during comparable runs. After a
later full-tilt ADS-B run, the user did a hand-temperature check and estimated the enclosure
at roughly **0.5-0.9 of its usual peak temperature**, adding that it felt better and had been
quite uncomfortable before. Follow-up caveat: the user then reported that the device was hot
and suspected that the flu had decreased their sensitivity to heat. These are subjective
touch reports from the same observer who earlier reported flu-like symptoms and said their
heat perception was flawed; the later "hot" report also means the hand estimate cannot be
used in either direction to conclude a thermal improvement. Later still the user reported
that the device temperature was down and it was **not too hot to touch** — the opposite
touch report from a short time earlier. These inconsistent touch observations are recorded
as unreliable qualitative field notes, not measured evidence, and do not replace the
probe/IR-camera A/B measurement (or a USB power-meter electrical-load comparison) with a
logged ambient/operating point. Stop and unplug if the device feels hot.

Previous behaviour for comparison: before the fixes, the log showed bursts of
`rtlsdr_demod_write_reg failed with -9` (187 in one run), async bulk status 4/5, a
device drop, automatic reopen/restart loops, and an abandoned handle that skipped tuner
standby. The device became hot and was unplugged. The fixed build keeps the required R820T
re-init once before streaming, removes the duplicate live-stream force apply, bounds retries,
stops on persistent control faults, does not auto-restart, and attempts tuner/demod standby
before abandoning a lost handle; the final 24 s ADS-B test logged zero errors and decoded
323 ADS-B / 521 Mode-S frames.

## A/B test to run when the temperature probe arrives

Goal: measure whether the fixed build reduces steady-state enclosure temperature versus the
pre-fix build under identical RF, gain, ambient and USB conditions.

### Setup
1. Attach the probe to the same physical spot on the enclosure for every run (top centre
   above the R820T/RTL2832U area, with tape/thermal pad), and log ambient air temperature
   next to the dongle.
2. Use the same USB port/cable, antenna, orientation and airflow; keep the laptop/CPU load
   and GUI workspace identical between runs.
3. Record the installed DLL hashes before each run to guarantee which build is under test.
4. Start each run from the same cooled state (record starting enclosure and ambient
   temperature; both near room temperature).
5. Configuration: RTL-SDR at 1090 MHz ADS-B, 2.4 MS/s, LNA 15 / MIX 14, SAGC enabled,
   profile ADS-B clip guard, VGA pin mode, same preset.

### Protocol
- Run A (pre-fix) and B (fixed), ideally alternating A/B or B/A on two days to remove
  ambient drift, minimum 30 minutes each; include the first 5 minutes as a transient.
- Log enclosure temperature, ambient temperature, `rtlsdr` log error counts, USB device
  presence and decoded ADS-B/Mode-S frame rates every 30 s.
- Compare: peak enclosure temperature, temperature at 5/15/30 min, temperature rise above
  ambient, rate of rise, and number of `-9`/async/fault lines.
- Do not deliberately run either build to a "heat-up": stop immediately if the enclosure
  becomes uncomfortably hot, if USB drops/reports errors, or if the probe approaches the
  safe handling limit for the sensor/dongle. Let the dongle cool fully and check USB
  enumeration before the next run.

### Results table (fill in when probe is available)

| Date | Build (hashes) | Duration | Ambient | Start temp | 5 min | 15 min | 30 min | Max temp | Log errors | Frames/s | Notes |
|---|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---|
| 2026-12-21 | fixed | several hours | n/a | n/a | n/a | n/a | n/a | not measured | 0 in 24 s check | 13.5 ADS-B/s in 24 s check | first touch observation invalidated (observer reported flu-like symptoms / flawed heat perception); later report after teardown fix: not "too hot to touch"; later full-tilt hand estimate ~0.5-0.9 of usual peak, felt better than the earlier uncomfortable runs, but then user reported it was hot and suspected flu reduced heat sensitivity, then later reported it was down/not too hot to touch (inconsistent touch reports; unreliable both ways); objective probe still needed |
| | | | | | | | | | | | |

## Notes to keep
- Do not conclude the thermal mechanism from touch alone; the probe A/B above is the
  quantitative confirmation.
- Keep the 1090 MHz ADS-B clip-guard operating point and the same firmware/DLL pair on both
  sides of the test so the comparison isolates the software build.
- If the fixed build still warms significantly, record probe placement, ambient, USB errors
  and whether the tuner/demod stays in standby after Stop/close.
