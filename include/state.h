#pragma once

#include "config.h"
#include "matrix.h"
#include "palettes.h"

struct FxSnap {
    bool power;
    uint8_t brightness;
    uint8_t effect;
    uint8_t speed;
    uint8_t intensity;
    RGB c1;
    RGB c2;
    RGB c3;
    PaletteView pal;
    MapConfig map;
    uint8_t whiteMode;
    uint8_t chip;
    uint8_t order;
    uint8_t pin;
    uint16_t currentMa;
    uint16_t maPerLed;
    bool sunriseRun;
    bool sunriseHold;
    uint8_t sunriseMin;
    uint32_t sunriseStartMs;
    uint8_t sunriseTargetBri;
    bool nightRun;
    uint8_t nightMin;
    uint32_t nightStartMs;
    uint8_t nightStartBri;
    uint32_t hwGen;
    uint8_t lang;
};

struct Preset {
    char name[20];
    uint8_t used;
    uint8_t power;
    uint8_t brightness;
    uint8_t effect;
    uint8_t palette;
    uint8_t speed;
    uint8_t intensity;
    uint8_t c1[3];
    uint8_t c2[3];
    uint8_t c3[3];
};

struct CustomPal {
    char name[20];
    uint8_t used;
    uint8_t count;
    PalStop stops[8];
};

struct SchedItem {
    uint8_t used;
    uint8_t enabled;
    uint8_t hour;
    uint8_t minute;
    uint8_t action;
    uint8_t days;
    uint8_t dur;
    uint8_t pad;
    uint16_t lastYday;
    uint16_t lastYear;
};

void stateInit();
void stateLock();
void stateUnlock();
void stateFillSnap(FxSnap& snap);
void stateFlushPoll();
void stateFlushNow();
void stateSetIoPaused(bool paused);

bool stateConsumePush();
void stateRequestPush();

void stateTogglePower();
void stateResetWifiAndAuth();
void stateResetSettings();

bool stateAuthCheck(const char* user, const char* pass);
void stateAuthUser(char* out, int cap);
bool stateSetAuth(const char* user, const char* pass);

uint8_t stateWifiMode();
void stateWifiCreds(char* ssid, int ssidCap, char* pass, int passCap);
void stateSetWifi(uint8_t mode, const char* ssid, const char* pass);

bool stateApplyStateJson(const char* json, int len);
bool stateApplyConfigJson(const char* json, int len);
bool stateApplySchedJson(const char* json, int len);
bool stateApplyPaletteJson(const char* json, int len);
bool statePresetCommand(const char* json, int len);
bool stateApplyTime(long unixSec, int tzMin, bool setTz);

void stateBuildStateJson(char* out, int cap, const char* ip, const char* host);
void stateBuildInfoJson(char* out, int cap, const char* ip, const char* host, const char* mode, uint32_t heap);
void stateBuildConfigJson(char* out, int cap);
void stateBuildEffectsJson(char* out, int cap);
void stateBuildPalettesJson(char* out, int cap);
void stateBuildPresetsJson(char* out, int cap);
void stateBuildSchedJson(char* out, int cap);
void stateBuildMapJson(char* out, int cap, const MapConfig& map);

bool stateTimeValid();
void statePollSchedule();
void stateNoteSunriseDone();
void stateNoteNightDone();

int stateLang();
void stateSetLang(int lang);
int stateTzMin();
bool stateTzManual();
