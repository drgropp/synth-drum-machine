#ifndef FW_QUALITY_H
#define FW_QUALITY_H
// The global quality setting (ECO / HIGH), chosen per computer (saved in the
// settings file, not the patch). It sets the oversampling factor of the
// nonlinear stages added in milestone 6a (LADDER, VCF drive, the VCA and
// MIXER saturation) and the VCO's anti-aliasing:
//
//   ECO   2x oversampling; VCO: 2-sample PolyBLEP / PolyBLAMP (as before 6a)
//   HIGH  4x oversampling; VCO: 4-sample B-spline BLEP / BLAMP (less aliasing)
//
// Read by the audio thread once per block (an atomic); set by the UI thread.
// The kick, the drum voices and EPIANO keep their own fixed 2x.

typedef enum { FW_QUALITY_ECO = 0, FW_QUALITY_HIGH = 1 } FwQuality;

void fw_quality_set(FwQuality q);
FwQuality fw_quality(void);
int fw_quality_os_factor(FwQuality q); // 2 or 4
const char* fw_quality_name(FwQuality q); // "ECO" / "HIGH"
// "ECO" / "HIGH" (any case) -> 0, or -1 if neither.
int fw_quality_parse(const char* s, FwQuality* out);

#endif
