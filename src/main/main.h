#include <stddef.h>

void UpdateSelectedAircraftUI(void);
void GetSelectedAircraftReadout(char *out, size_t size);

float GetRadarLat(void);
float GetRadarLon(void);
float GetRadarRange(void);
float GetRadarPoll(void);
float GetAircraftCycle(void);
float GetFunFactSeconds(void);
void SetFunFactSeconds(float seconds);
void ResetAircraftCycleTimer(void);

void SetRadarSettings(
    float lat,
    float lon,
    float rangeKm,
    float pollSeconds,
    float cycleSeconds);

void SaveRadarSettings(
    float lat,
    float lon,
    float rangeKm,
    float pollSeconds,
    float cycleSeconds);
