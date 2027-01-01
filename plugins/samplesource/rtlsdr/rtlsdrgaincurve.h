#ifndef INCLUDE_RTLSDRGAINCURVE_H
#define INCLUDE_RTLSDRGAINCURVE_H

// Reference R820T/R828D gain maps (built-in reference tables).
float r82xxIfAgcRawToGainDb(int raw);
int r82xxGainDbToIfAgcRaw(float gainDb);
float rtlsdrLnaGainDb(int index);
float rtlsdrMixGainDb(int index);

#endif // INCLUDE_RTLSDRGAINCURVE_H
