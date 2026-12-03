#include "state.h"

#include "effects.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <Preferences.h>
#include <esp_sntp.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

namespace {

constexpr uint32_t kMagic = 0x4C414D50;
constexpr uint16_t kVer = 1;

#pragma pack(push, 1)
struct LampCfg {
    uint32_t magic;
    uint16_t ver;
    uint8_t power;
    uint8_t brightness;
    uint8_t effect;
    uint8_t palette;
    uint8_t speed;
    uint8_t intensity;
    uint8_t c1[3];
    uint8_t c2[3];
    uint8_t c3[3];
    uint8_t chip;
    uint8_t order;
    uint8_t pin;
    uint16_t width;
    uint16_t height;
    uint8_t major;
    uint8_t serpentine;
    uint8_t corner;
    uint8_t rotation;
    uint8_t mirror;
    uint8_t whiteMode;
    uint16_t currentMa;
    uint16_t maPerLed;
    uint8_t lang;
    int16_t tzMin;
    uint8_t tzManual;
    uint8_t sunriseMin;
    uint8_t nightMin;
};
struct WifiCfg {
    uint32_t magic;
    uint8_t mode;
    char ssid[33];
    char pass[65];
};
struct AuthCfg {
    uint32_t magic;
    char user[33];
    char pass[65];
};
#pragma pack(pop)

struct Runtime {
    LampCfg cfg;
    WifiCfg wifi;
    AuthCfg auth;
    Preset presets[PRESET_COUNT];
    CustomPal pals[CUSTOM_PAL_COUNT];
    SchedItem sched[SCHED_COUNT];
    bool sunriseRun;
    bool sunriseHold;
    uint32_t sunriseStartMs;
    uint8_t sunriseTargetBri;
    bool nightRun;
    uint32_t nightStartMs;
    uint8_t nightStartBri;
    uint32_t hwGen;
    bool lampDirty;
    bool wifiDirty;
    bool authDirty;
    bool presetDirty;
    bool palDirty;
    bool schedDirty;
    bool push;
    bool ioPaused;
};

Runtime g;
SemaphoreHandle_t gMu;

uint16_t defaultMaLed(uint8_t chip) {
    if (chip == CHIP_WS2815) return 15;
    if (chip == CHIP_SK6812) return 80;
    return 60;
}

void defaultLamp(LampCfg& c) {
    memset(&c, 0, sizeof(c));
    c.magic = kMagic;
    c.ver = kVer;
    c.power = 0;
    c.brightness = 128;
    c.effect = 0;
    c.palette = 5;
    c.speed = 128;
    c.intensity = 160;
    c.c1[0] = 255;
    c.c1[1] = 180;
    c.c1[2] = 80;
    c.c2[0] = 255;
    c.c2[1] = 40;
    c.c2[2] = 0;
    c.c3[0] = 255;
    c.c3[1] = 244;
    c.c3[2] = 220;
    c.chip = CHIP_WS2812B;
    c.order = ORD_GRB;
    c.pin = PIN_DATA_DEFAULT;
    c.width = 16;
    c.height = 1;
    c.major = 0;
    c.serpentine = 1;
    c.corner = 0;
    c.rotation = 0;
    c.mirror = 0;
    c.whiteMode = 0;
    c.currentMa = 1500;
    c.maPerLed = 60;
    c.lang = 0;
    c.tzMin = 180;
    c.tzManual = 0;
    c.sunriseMin = 15;
    c.nightMin = 30;
}

void defaultWifi(WifiCfg& w) {
    memset(&w, 0, sizeof(w));
    w.magic = kMagic;
    w.mode = WIFI_PORTAL;
}

void defaultAuth(AuthCfg& a) {
    memset(&a, 0, sizeof(a));
    a.magic = kMagic;
    strncpy(a.user, DEFAULT_USER, sizeof(a.user) - 1);
    strncpy(a.pass, DEFAULT_PASS, sizeof(a.pass) - 1);
}

template <typename T>
bool loadBlob(const char* ns, T& dst) {
    Preferences prefs;
    if (!prefs.begin(ns, true)) return false;
    size_t n = prefs.getBytes("cfg", &dst, sizeof(dst));
    prefs.end();
    return n == sizeof(dst) && dst.magic == kMagic;
}

template <typename T>
void saveBlob(const char* ns, const T& src) {
    Preferences prefs;
    if (!prefs.begin(ns, false)) {
        Serial.printf("NVS open failed: %s\n", ns);
        return;
    }
    size_t n = prefs.putBytes("cfg", &src, sizeof(src));
    prefs.end();
    if (n != sizeof(src)) Serial.printf("NVS write failed: %s\n", ns);
}

void loadList(const char* ns, void* dst, size_t bytes) {
    Preferences prefs;
    if (!prefs.begin(ns, true)) return;
    prefs.getBytes("cfg", dst, bytes);
    prefs.end();
}

void saveList(const char* ns, const void* src, size_t bytes) {
    Preferences prefs;
    if (!prefs.begin(ns, false)) {
        Serial.printf("NVS open failed: %s\n", ns);
        return;
    }
    size_t n = prefs.putBytes("cfg", src, bytes);
    prefs.end();
    if (n != bytes) Serial.printf("NVS write failed: %s\n", ns);
}

void copyText(char* dst, int cap, const char* src) {
    int j = 0;
    if (!src) src = "";
    for (int i = 0; src[i] && j < cap - 1; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c < 32) continue;
        dst[j++] = (char)c;
    }
    dst[j] = 0;
}

void cancelOverlays() {
    g.sunriseRun = false;
    g.sunriseHold = false;
    g.nightRun = false;
}

void bumpHw() { g.hwGen++; }

int clampInt(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

void activePalette(uint8_t index, PaletteView& out) {
    if (index >= BUILTIN_PAL_COUNT) {
        int slot = index - BUILTIN_PAL_COUNT;
        if (slot >= 0 && slot < CUSTOM_PAL_COUNT && g.pals[slot].used && g.pals[slot].count > 0) {
            out.count = g.pals[slot].count > 8 ? 8 : g.pals[slot].count;
            for (uint8_t i = 0; i < 8; i++) out.stops[i] = g.pals[slot].stops[i];
            return;
        }
    }
    int builtin = index < BUILTIN_PAL_COUNT ? index : 0;
    builtinPalette(builtin, out);
}

void fillSnapLocked(FxSnap& s) {
    memset(&s, 0, sizeof(s));
    s.power = g.cfg.power != 0;
    s.brightness = g.cfg.brightness;
    s.effect = g.cfg.effect;
    s.speed = g.cfg.speed;
    s.intensity = g.cfg.intensity;
    s.c1 = RGB{g.cfg.c1[0], g.cfg.c1[1], g.cfg.c1[2]};
    s.c2 = RGB{g.cfg.c2[0], g.cfg.c2[1], g.cfg.c2[2]};
    s.c3 = RGB{g.cfg.c3[0], g.cfg.c3[1], g.cfg.c3[2]};
    activePalette(g.cfg.palette, s.pal);
    s.map.width = g.cfg.width;
    s.map.height = g.cfg.height;
    s.map.corner = g.cfg.corner;
    s.map.major = g.cfg.major;
    s.map.serpentine = g.cfg.serpentine;
    s.map.rotation = g.cfg.rotation;
    s.map.mirror = g.cfg.mirror;
    s.whiteMode = g.cfg.whiteMode;
    s.chip = g.cfg.chip;
    s.order = g.cfg.order;
    s.pin = g.cfg.pin;
    s.currentMa = g.cfg.currentMa;
    s.maPerLed = g.cfg.maPerLed;
    s.sunriseRun = g.sunriseRun;
    s.sunriseHold = g.sunriseHold;
    s.sunriseMin = g.cfg.sunriseMin;
    s.sunriseStartMs = g.sunriseStartMs;
    s.sunriseTargetBri = g.sunriseTargetBri;
    s.nightRun = g.nightRun;
    s.nightMin = g.cfg.nightMin;
    s.nightStartMs = g.nightStartMs;
    s.nightStartBri = g.nightStartBri;
    s.hwGen = g.hwGen;
    s.lang = g.cfg.lang;
}

void readColor(JsonVariant v, uint8_t dst[3]) {
    if (!v.is<JsonArray>()) return;
    JsonArray a = v.as<JsonArray>();
    if (a.size() < 3) return;
    dst[0] = (uint8_t)clampInt(a[0] | 0, 0, 255);
    dst[1] = (uint8_t)clampInt(a[1] | 0, 0, 255);
    dst[2] = (uint8_t)clampInt(a[2] | 0, 0, 255);
}

void startSunrise(uint8_t minutes) {
    g.nightRun = false;
    g.sunriseHold = false;
    g.sunriseRun = true;
    g.cfg.power = 1;
    g.cfg.sunriseMin = minutes;
    g.sunriseTargetBri = g.cfg.brightness == 0 ? 128 : g.cfg.brightness;
    g.sunriseStartMs = millis();
    g.lampDirty = true;
}

void startNight(uint8_t minutes) {
    g.sunriseRun = false;
    g.sunriseHold = false;
    g.nightRun = true;
    g.cfg.power = 1;
    g.cfg.nightMin = minutes;
    g.nightStartBri = g.cfg.brightness == 0 ? 128 : g.cfg.brightness;
    g.nightStartMs = millis();
    g.lampDirty = true;
}

bool sameClock(const SchedItem& item, const tm& now) {
    return item.lastYear == (uint16_t)(now.tm_year + 1900) && item.lastYday == (uint16_t)now.tm_yday;
}

void applyConfigFields(JsonObject obj, bool& ok) {
    auto has = [&](const char* k) { return !obj[k].isNull(); };
    if (has("chip")) g.cfg.chip = (uint8_t)clampInt(obj["chip"] | 0, 0, 2);
    if (has("order")) g.cfg.order = (uint8_t)clampInt(obj["order"] | 0, 0, ORD_COUNT - 1);
    if (has("pin")) {
        int pin = obj["pin"] | 0;
        if (!pinAllowed(pin)) {
            ok = false;
            return;
        }
        g.cfg.pin = (uint8_t)pin;
    }
    int w = has("w") ? (obj["w"] | 0) : g.cfg.width;
    int h = has("h") ? (obj["h"] | 0) : g.cfg.height;
    if (w < 1 || h < 1 || w > MAX_LEDS || h > MAX_LEDS || w * h > MAX_LEDS) {
        ok = false;
        return;
    }
    g.cfg.width = (uint16_t)w;
    g.cfg.height = (uint16_t)h;
    if (has("major")) g.cfg.major = (uint8_t)clampInt(obj["major"] | 0, 0, 1);
    if (has("serp")) g.cfg.serpentine = (obj["serp"] | 0) ? 1 : 0;
    if (has("corner")) g.cfg.corner = (uint8_t)clampInt(obj["corner"] | 0, 0, 3);
    if (has("rot")) g.cfg.rotation = (uint8_t)clampInt(obj["rot"] | 0, 0, 3);
    if (has("mirror")) g.cfg.mirror = (obj["mirror"] | 0) ? 1 : 0;
    if (has("white")) g.cfg.whiteMode = (uint8_t)clampInt(obj["white"] | 0, 0, 1);
    if (has("ma")) g.cfg.currentMa = (uint16_t)clampInt(obj["ma"] | 0, 0, 30000);
    if (has("maLed")) g.cfg.maPerLed = (uint16_t)clampInt(obj["maLed"] | 0, 1, 200);
    else if (has("chip")) g.cfg.maPerLed = defaultMaLed(g.cfg.chip);
    if (has("tz")) {
        g.cfg.tzMin = (int16_t)clampInt(obj["tz"] | 180, -12 * 60, 14 * 60);
        g.cfg.tzManual = 1;
    }
    if (g.cfg.chip == CHIP_SK6812 && g.cfg.order < ORD_GRBW) {
        if (g.cfg.order == ORD_RGB) g.cfg.order = ORD_RGBW;
        else if (g.cfg.order == ORD_BGR) g.cfg.order = ORD_BGRW;
        else g.cfg.order = ORD_GRBW;
    }
    ok = true;
}

}  // namespace

void stateInit() {
    gMu = xSemaphoreCreateMutex();
    defaultLamp(g.cfg);
    defaultWifi(g.wifi);
    defaultAuth(g.auth);
    memset(g.presets, 0, sizeof(g.presets));
    memset(g.pals, 0, sizeof(g.pals));
    memset(g.sched, 0, sizeof(g.sched));
    LampCfg lamp;
    if (loadBlob("lamp", lamp) && lamp.ver == kVer) g.cfg = lamp;
    else Serial.println("NVS lamp defaults");
    if (g.cfg.width < 1 || g.cfg.height < 1 || g.cfg.width * g.cfg.height > MAX_LEDS) {
        g.cfg.width = 16;
        g.cfg.height = 1;
    }
    if (!pinAllowed(g.cfg.pin)) g.cfg.pin = PIN_DATA_DEFAULT;
    if (g.wifi.mode > WIFI_DIRECT) g.wifi.mode = WIFI_PORTAL;
    g.wifi.ssid[sizeof(g.wifi.ssid) - 1] = 0;
    g.wifi.pass[sizeof(g.wifi.pass) - 1] = 0;
    g.auth.user[sizeof(g.auth.user) - 1] = 0;
    g.auth.pass[sizeof(g.auth.pass) - 1] = 0;
    WifiCfg wifi;
    if (loadBlob("wifi", wifi)) g.wifi = wifi;
    else Serial.println("NVS wifi defaults, portal");
    AuthCfg auth;
    if (loadBlob("auth", auth) && auth.user[0]) g.auth = auth;
    loadList("pres", g.presets, sizeof(g.presets));
    loadList("pals", g.pals, sizeof(g.pals));
    loadList("schd", g.sched, sizeof(g.sched));
    g.hwGen = 1;
    Serial.printf("NVS ready, mode %u, %ux%u pin %u\n", g.wifi.mode, g.cfg.width, g.cfg.height, g.cfg.pin);
}

void stateLock() { xSemaphoreTake(gMu, portMAX_DELAY); }
void stateUnlock() { xSemaphoreGive(gMu); }

void stateFillSnap(FxSnap& snap) {
    stateLock();
    fillSnapLocked(snap);
    stateUnlock();
}

void stateSetIoPaused(bool paused) {
    stateLock();
    g.ioPaused = paused;
    stateUnlock();
}

void stateFlushNow() {
    stateLock();
    bool lamp = g.lampDirty;
    bool wifi = g.wifiDirty;
    bool auth = g.authDirty;
    bool preset = g.presetDirty;
    bool pal = g.palDirty;
    bool sched = g.schedDirty;
    LampCfg lampCopy = g.cfg;
    WifiCfg wifiCopy = g.wifi;
    AuthCfg authCopy = g.auth;
    g.lampDirty = g.wifiDirty = g.authDirty = false;
    g.presetDirty = g.palDirty = g.schedDirty = false;
    if (preset) saveList("pres", g.presets, sizeof(g.presets));
    if (pal) saveList("pals", g.pals, sizeof(g.pals));
    if (sched) saveList("schd", g.sched, sizeof(g.sched));
    stateUnlock();
    if (lamp) saveBlob("lamp", lampCopy);
    if (wifi) saveBlob("wifi", wifiCopy);
    if (auth) saveBlob("auth", authCopy);
}

void stateFlushPoll() {
    static uint32_t last = 0;
    stateLock();
    bool dirty = g.lampDirty || g.wifiDirty || g.authDirty || g.presetDirty || g.palDirty || g.schedDirty;
    bool paused = g.ioPaused;
    stateUnlock();
    if (!dirty || paused) return;
    if (millis() - last < 1500) return;
    last = millis();
    stateFlushNow();
}

bool stateConsumePush() {
    stateLock();
    bool v = g.push;
    g.push = false;
    stateUnlock();
    return v;
}

void stateRequestPush() {
    stateLock();
    g.push = true;
    stateUnlock();
}

void stateTogglePower() {
    stateLock();
    g.cfg.power = g.cfg.power ? 0 : 1;
    cancelOverlays();
    g.lampDirty = true;
    g.push = true;
    stateUnlock();
}

void stateResetWifiAndAuth() {
    stateLock();
    defaultWifi(g.wifi);
    defaultAuth(g.auth);
    g.wifiDirty = true;
    g.authDirty = true;
    g.push = true;
    stateUnlock();
    stateFlushNow();
    Serial.println("WiFi and login reset");
}

void stateResetSettings() {
    stateLock();
    uint8_t lang = g.cfg.lang;
    int16_t tz = g.cfg.tzMin;
    uint8_t manual = g.cfg.tzManual;
    defaultLamp(g.cfg);
    g.cfg.lang = lang;
    g.cfg.tzMin = tz;
    g.cfg.tzManual = manual;
    memset(g.presets, 0, sizeof(g.presets));
    memset(g.pals, 0, sizeof(g.pals));
    memset(g.sched, 0, sizeof(g.sched));
    cancelOverlays();
    bumpHw();
    g.lampDirty = g.presetDirty = g.palDirty = g.schedDirty = true;
    g.push = true;
    stateUnlock();
    stateFlushNow();
    Serial.println("lamp settings reset");
}

bool stateAuthCheck(const char* user, const char* pass) {
    if (!user || !pass) return false;
    stateLock();
    bool ok = strcmp(user, g.auth.user) == 0 && strcmp(pass, g.auth.pass) == 0;
    stateUnlock();
    return ok;
}

void stateAuthUser(char* out, int cap) {
    stateLock();
    copyText(out, cap, g.auth.user);
    stateUnlock();
}

bool stateSetAuth(const char* user, const char* pass) {
    if (!user || !pass || !user[0] || !pass[0]) return false;
    if (strlen(user) > 32 || strlen(pass) > 64) return false;
    stateLock();
    copyText(g.auth.user, sizeof(g.auth.user), user);
    copyText(g.auth.pass, sizeof(g.auth.pass), pass);
    g.auth.magic = kMagic;
    g.authDirty = true;
    g.push = true;
    stateUnlock();
    stateFlushNow();
    Serial.println("login updated");
    return true;
}

uint8_t stateWifiMode() {
    stateLock();
    uint8_t m = g.wifi.mode;
    stateUnlock();
    return m;
}

void stateWifiCreds(char* ssid, int ssidCap, char* pass, int passCap) {
    stateLock();
    copyText(ssid, ssidCap, g.wifi.ssid);
    if (pass && passCap > 0) {
        strncpy(pass, g.wifi.pass, passCap - 1);
        pass[passCap - 1] = 0;
    }
    stateUnlock();
}

void stateSetWifi(uint8_t mode, const char* ssid, const char* pass) {
    stateLock();
    g.wifi.magic = kMagic;
    g.wifi.mode = mode;
    if (ssid) copyText(g.wifi.ssid, sizeof(g.wifi.ssid), ssid);
    if (pass) {
        strncpy(g.wifi.pass, pass, sizeof(g.wifi.pass) - 1);
        g.wifi.pass[sizeof(g.wifi.pass) - 1] = 0;
    }
    if (mode != WIFI_STA) {
        g.wifi.ssid[0] = 0;
        g.wifi.pass[0] = 0;
    }
    g.wifiDirty = true;
    stateUnlock();
    stateFlushNow();
    Serial.printf("wifi mode %u\n", mode);
}

static void applyTzClock(int16_t tzMin) {
    configTime((long)tzMin * 60L, 0, "pool.ntp.org", "time.nist.gov");
}

bool stateApplyTime(long unixSec, int tzMin, bool setTz) {
    stateLock();
    bool manual = g.cfg.tzManual != 0;
    if (setTz && !manual) {
        g.cfg.tzMin = (int16_t)clampInt(tzMin, -12 * 60, 14 * 60);
        g.lampDirty = true;
    }
    int16_t tz = g.cfg.tzMin;
    stateUnlock();
    bool ntp = sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED;
    if (!ntp && unixSec > 1700000000L) {
        timeval tv = {};
        tv.tv_sec = unixSec;
        settimeofday(&tv, nullptr);
        Serial.println("clock set from browser");
    }
    applyTzClock(tz);
    return true;
}

bool stateApplyStateJson(const char* json, int len) {
    JsonDocument doc;
    if (deserializeJson(doc, json, len)) return false;
    JsonObject obj = doc.as<JsonObject>();
    stateLock();
    bool visual = false;
    auto putU8 = [&](const char* key, uint8_t& dst, int lo, int hi) {
        if (obj[key].isNull()) return;
        uint8_t v = (uint8_t)clampInt(obj[key] | 0, lo, hi);
        if (v != dst) {
            dst = v;
            visual = true;
        }
    };
    if (!obj["on"].isNull()) {
        uint8_t v = obj["on"] ? 1 : 0;
        if (v != g.cfg.power) {
            g.cfg.power = v;
            visual = true;
        }
    }
    putU8("bri", g.cfg.brightness, 0, 255);
    putU8("fx", g.cfg.effect, 0, FX_COUNT - 1);
    putU8("pal", g.cfg.palette, 0, PAL_COUNT - 1);
    putU8("sx", g.cfg.speed, 0, 255);
    putU8("ix", g.cfg.intensity, 0, 255);
    auto putColor = [&](const char* key, uint8_t dst[3]) {
        if (obj[key].isNull()) return;
        uint8_t prev[3] = {dst[0], dst[1], dst[2]};
        readColor(obj[key], dst);
        if (prev[0] != dst[0] || prev[1] != dst[1] || prev[2] != dst[2]) visual = true;
    };
    putColor("c1", g.cfg.c1);
    putColor("c2", g.cfg.c2);
    putColor("c3", g.cfg.c3);
    if (!obj["lang"].isNull()) {
        const char* lang = obj["lang"] | "";
        if (strcmp(lang, "en") == 0) g.cfg.lang = 1;
        else if (strcmp(lang, "ru") == 0) g.cfg.lang = 0;
        else g.cfg.lang = (uint8_t)clampInt(obj["lang"] | 0, 0, 1);
    }
    bool overlayCmd = !obj["sunrise"].isNull() || !obj["night"].isNull();
    if (visual && !overlayCmd) cancelOverlays();
    if (!obj["sunrise"].isNull()) {
        int m = obj["sunrise"] | 0;
        if (m <= 0) cancelOverlays();
        else startSunrise((uint8_t)clampInt(m, 1, 60));
    }
    if (!obj["night"].isNull()) {
        int m = obj["night"] | 0;
        if (m <= 0) {
            g.nightRun = false;
        } else {
            startNight((uint8_t)clampInt(m, 1, 180));
        }
    }
    g.lampDirty = true;
    g.push = true;
    stateUnlock();
    return true;
}

bool stateApplyConfigJson(const char* json, int len) {
    JsonDocument doc;
    if (deserializeJson(doc, json, len)) return false;
    stateLock();
    LampCfg backup = g.cfg;
    bool ok = true;
    applyConfigFields(doc.as<JsonObject>(), ok);
    if (!ok) {
        g.cfg = backup;
        stateUnlock();
        return false;
    }
    bumpHw();
    g.lampDirty = true;
    g.push = true;
    int16_t tz = g.cfg.tzMin;
    uint16_t w = g.cfg.width;
    uint16_t h = g.cfg.height;
    uint8_t pin = g.cfg.pin;
    uint8_t chip = g.cfg.chip;
    stateUnlock();
    applyTzClock(tz);
    Serial.printf("config %ux%u pin %u chip %u\n", w, h, pin, chip);
    return true;
}

bool stateApplySchedJson(const char* json, int len) {
    JsonDocument doc;
    if (deserializeJson(doc, json, len)) return false;
    JsonArray items = doc["items"].as<JsonArray>();
    if (items.isNull()) return false;
    stateLock();
    memset(g.sched, 0, sizeof(g.sched));
    int n = 0;
    for (JsonObject it : items) {
        if (n >= SCHED_COUNT) break;
        SchedItem& s = g.sched[n++];
        s.used = 1;
        s.enabled = it["en"] ? 1 : 0;
        s.hour = (uint8_t)clampInt(it["h"] | 0, 0, 23);
        s.minute = (uint8_t)clampInt(it["m"] | 0, 0, 59);
        s.action = (uint8_t)clampInt(it["act"] | 0, 0, 3);
        s.days = (uint8_t)clampInt(it["days"] | 127, 0, 127);
        s.dur = (uint8_t)clampInt(it["dur"] | 15, 1, 180);
    }
    g.schedDirty = true;
    g.push = true;
    stateUnlock();
    stateFlushNow();
    return true;
}

bool stateApplyPaletteJson(const char* json, int len) {
    JsonDocument doc;
    if (deserializeJson(doc, json, len)) return false;
    int id = doc["id"] | -1;
    if (id < 0 || id >= CUSTOM_PAL_COUNT) return false;
    stateLock();
    CustomPal& p = g.pals[id];
    memset(&p, 0, sizeof(p));
    copyText(p.name, sizeof(p.name), doc["name"] | "palette");
    JsonArray stops = doc["stops"].as<JsonArray>();
    uint8_t count = 0;
    for (JsonObject st : stops) {
        if (count >= 8) break;
        p.stops[count].pos = (uint8_t)clampInt(st["p"] | 0, 0, 255);
        p.stops[count].r = (uint8_t)clampInt(st["r"] | 0, 0, 255);
        p.stops[count].g = (uint8_t)clampInt(st["g"] | 0, 0, 255);
        p.stops[count].b = (uint8_t)clampInt(st["b"] | 0, 0, 255);
        count++;
    }
    if (count >= 2) {
        for (uint8_t i = 1; i < count; i++) {
            if (p.stops[i].pos < p.stops[i - 1].pos) p.stops[i].pos = p.stops[i - 1].pos;
        }
    }
    p.count = count;
    p.used = count > 0 ? 1 : 0;
    g.palDirty = true;
    g.push = true;
    stateUnlock();
    stateFlushNow();
    return true;
}

bool statePresetCommand(const char* json, int len) {
    JsonDocument doc;
    if (deserializeJson(doc, json, len)) return false;
    int id = doc["id"] | -1;
    if (id < 0 || id >= PRESET_COUNT) return false;
    stateLock();
    Preset& p = g.presets[id];
    if (doc["delete"]) {
        memset(&p, 0, sizeof(p));
    } else if (doc["save"]) {
        memset(&p, 0, sizeof(p));
        copyText(p.name, sizeof(p.name), doc["name"] | "preset");
        if (!p.name[0]) copyText(p.name, sizeof(p.name), "preset");
        p.used = 1;
        p.power = g.cfg.power;
        p.brightness = g.cfg.brightness;
        p.effect = g.cfg.effect;
        p.palette = g.cfg.palette;
        p.speed = g.cfg.speed;
        p.intensity = g.cfg.intensity;
        memcpy(p.c1, g.cfg.c1, 3);
        memcpy(p.c2, g.cfg.c2, 3);
        memcpy(p.c3, g.cfg.c3, 3);
    } else if (doc["load"]) {
        if (!p.used) {
            stateUnlock();
            return false;
        }
        g.cfg.power = p.power;
        g.cfg.brightness = p.brightness;
        g.cfg.effect = p.effect;
        g.cfg.palette = p.palette;
        g.cfg.speed = p.speed;
        g.cfg.intensity = p.intensity;
        memcpy(g.cfg.c1, p.c1, 3);
        memcpy(g.cfg.c2, p.c2, 3);
        memcpy(g.cfg.c3, p.c3, 3);
        cancelOverlays();
        g.lampDirty = true;
    } else {
        stateUnlock();
        return false;
    }
    g.presetDirty = true;
    g.push = true;
    stateUnlock();
    stateFlushNow();
    return true;
}

static bool writeJson(char* out, int cap, const JsonDocument& doc) {
    size_t n = serializeJson(doc, out, cap);
    if (n == 0 || n >= (size_t)cap) {
        snprintf(out, cap, "{\"err\":\"overflow\"}");
        return false;
    }
    return true;
}

void stateBuildStateJson(char* out, int cap, const char* ip, const char* host) {
    stateLock();
    JsonDocument doc;
    doc["on"] = g.cfg.power != 0;
    doc["bri"] = g.cfg.brightness;
    doc["fx"] = g.cfg.effect;
    doc["pal"] = g.cfg.palette;
    doc["sx"] = g.cfg.speed;
    doc["ix"] = g.cfg.intensity;
    JsonArray c1 = doc["c1"].to<JsonArray>();
    c1.add(g.cfg.c1[0]);
    c1.add(g.cfg.c1[1]);
    c1.add(g.cfg.c1[2]);
    JsonArray c2 = doc["c2"].to<JsonArray>();
    c2.add(g.cfg.c2[0]);
    c2.add(g.cfg.c2[1]);
    c2.add(g.cfg.c2[2]);
    JsonArray c3 = doc["c3"].to<JsonArray>();
    c3.add(g.cfg.c3[0]);
    c3.add(g.cfg.c3[1]);
    c3.add(g.cfg.c3[2]);
    doc["lang"] = g.cfg.lang ? "en" : "ru";
    doc["sunrise"] = g.sunriseRun || g.sunriseHold;
    doc["sunrise_min"] = g.cfg.sunriseMin;
    doc["night"] = g.nightRun;
    doc["night_min"] = g.cfg.nightMin;
    doc["ip"] = ip ? ip : "";
    doc["host"] = host ? host : "";
    doc["fx_key"] = effectKey(g.cfg.effect);
    stateUnlock();
    writeJson(out, cap, doc);
}

void stateBuildInfoJson(char* out, int cap, const char* ip, const char* host, const char* mode, uint32_t heap) {
    stateLock();
    JsonDocument doc;
    doc["ver"] = FW_VERSION;
    doc["ip"] = ip ? ip : "";
    doc["host"] = host ? host : "";
    doc["mode"] = mode ? mode : "";
    doc["heap"] = heap;
    doc["leds"] = g.cfg.width * g.cfg.height;
    doc["max"] = MAX_LEDS;
    doc["w"] = g.cfg.width;
    doc["h"] = g.cfg.height;
    doc["user"] = g.auth.user;
    stateUnlock();
    writeJson(out, cap, doc);
}

void stateBuildConfigJson(char* out, int cap) {
    stateLock();
    JsonDocument doc;
    doc["chip"] = g.cfg.chip;
    doc["order"] = g.cfg.order;
    doc["pin"] = g.cfg.pin;
    doc["w"] = g.cfg.width;
    doc["h"] = g.cfg.height;
    doc["major"] = g.cfg.major;
    doc["serp"] = g.cfg.serpentine;
    doc["corner"] = g.cfg.corner;
    doc["rot"] = g.cfg.rotation;
    doc["mirror"] = g.cfg.mirror;
    doc["white"] = g.cfg.whiteMode;
    doc["ma"] = g.cfg.currentMa;
    doc["maLed"] = g.cfg.maPerLed;
    doc["tz"] = g.cfg.tzMin;
    stateUnlock();
    writeJson(out, cap, doc);
}

void stateBuildEffectsJson(char* out, int cap) {
    JsonDocument doc;
    JsonArray arr = doc.to<JsonArray>();
    for (int i = 0; i < FX_COUNT; i++) {
        JsonObject o = arr.add<JsonObject>();
        o["id"] = i;
        o["key"] = effectKey(i);
    }
    writeJson(out, cap, doc);
}

void stateBuildPalettesJson(char* out, int cap) {
    stateLock();
    JsonDocument doc;
    JsonArray arr = doc.to<JsonArray>();
    for (int i = 0; i < BUILTIN_PAL_COUNT; i++) {
        JsonObject o = arr.add<JsonObject>();
        o["id"] = i;
        o["key"] = paletteKey(i);
        o["custom"] = false;
    }
    for (int i = 0; i < CUSTOM_PAL_COUNT; i++) {
        JsonObject o = arr.add<JsonObject>();
        o["id"] = BUILTIN_PAL_COUNT + i;
        o["slot"] = i;
        o["key"] = "custom";
        o["name"] = g.pals[i].name;
        o["custom"] = true;
        o["used"] = g.pals[i].used != 0;
        JsonArray stops = o["stops"].to<JsonArray>();
        for (uint8_t s = 0; s < g.pals[i].count && s < 8; s++) {
            JsonObject st = stops.add<JsonObject>();
            st["p"] = g.pals[i].stops[s].pos;
            st["r"] = g.pals[i].stops[s].r;
            st["g"] = g.pals[i].stops[s].g;
            st["b"] = g.pals[i].stops[s].b;
        }
    }
    stateUnlock();
    writeJson(out, cap, doc);
}

void stateBuildPresetsJson(char* out, int cap) {
    stateLock();
    JsonDocument doc;
    JsonArray arr = doc.to<JsonArray>();
    for (int i = 0; i < PRESET_COUNT; i++) {
        const Preset& p = g.presets[i];
        JsonObject o = arr.add<JsonObject>();
        o["id"] = i;
        o["used"] = p.used != 0;
        o["name"] = p.name;
        o["on"] = p.power != 0;
        o["bri"] = p.brightness;
        o["fx"] = p.effect;
        o["pal"] = p.palette;
        o["sx"] = p.speed;
        o["ix"] = p.intensity;
    }
    stateUnlock();
    writeJson(out, cap, doc);
}

void stateBuildSchedJson(char* out, int cap) {
    stateLock();
    JsonDocument doc;
    JsonArray arr = doc["items"].to<JsonArray>();
    for (int i = 0; i < SCHED_COUNT; i++) {
        const SchedItem& s = g.sched[i];
        if (!s.used) continue;
        JsonObject o = arr.add<JsonObject>();
        o["id"] = i;
        o["en"] = s.enabled != 0;
        o["h"] = s.hour;
        o["m"] = s.minute;
        o["act"] = s.action;
        o["days"] = s.days;
        o["dur"] = s.dur;
    }
    stateUnlock();
    writeJson(out, cap, doc);
}

void stateBuildMapJson(char* out, int cap, const MapConfig& map) {
    if (map.width < 1 || map.height < 1 || (int)map.width * map.height > MAX_LEDS) {
        snprintf(out, cap, "{\"err\":\"size\"}");
        return;
    }
    JsonDocument doc;
    JsonArray arr = doc["idx"].to<JsonArray>();
    for (int y = 0; y < map.height; y++) {
        for (int x = 0; x < map.width; x++) arr.add(panelToIndex(map, x, y));
    }
    doc["w"] = map.width;
    doc["h"] = map.height;
    writeJson(out, cap, doc);
}

bool stateTimeValid() {
    return time(nullptr) > 1700000000L;
}

void statePollSchedule() {
    if (!stateTimeValid()) return;
    time_t nowSec = time(nullptr);
    tm now = {};
    localtime_r(&nowSec, &now);
    int mondayBit = now.tm_wday == 0 ? 6 : now.tm_wday - 1;
    stateLock();
    bool changed = false;
    for (int i = 0; i < SCHED_COUNT; i++) {
        SchedItem& s = g.sched[i];
        if (!s.used || !s.enabled) continue;
        if (s.days && !(s.days & (1 << mondayBit))) continue;
        if (s.hour != now.tm_hour || s.minute != now.tm_min) continue;
        if (sameClock(s, now)) continue;
        s.lastYear = (uint16_t)(now.tm_year + 1900);
        s.lastYday = (uint16_t)now.tm_yday;
        g.schedDirty = true;
        changed = true;
        uint8_t dur = s.dur ? s.dur : 15;
        if (s.action == SCHED_OFF) {
            g.cfg.power = 0;
            cancelOverlays();
            g.lampDirty = true;
        } else if (s.action == SCHED_ON) {
            g.cfg.power = 1;
            cancelOverlays();
            g.lampDirty = true;
        } else if (s.action == SCHED_SUNRISE) {
            startSunrise((uint8_t)clampInt(dur, 1, 60));
        } else if (s.action == SCHED_NIGHT) {
            startNight((uint8_t)clampInt(dur, 1, 180));
        }
        Serial.printf("schedule %d act %u\n", i, s.action);
    }
    if (changed) g.push = true;
    stateUnlock();
}

void stateNoteSunriseDone() {
    stateLock();
    if (g.sunriseRun) {
        g.sunriseRun = false;
        g.sunriseHold = true;
        g.cfg.power = 1;
        g.push = true;
    }
    stateUnlock();
}

void stateNoteNightDone() {
    stateLock();
    if (g.nightRun) {
        g.nightRun = false;
        g.cfg.power = 0;
        g.lampDirty = true;
        g.push = true;
        Serial.println("nightlight off");
    }
    stateUnlock();
}

int stateLang() {
    stateLock();
    int v = g.cfg.lang;
    stateUnlock();
    return v;
}

void stateSetLang(int lang) {
    stateLock();
    g.cfg.lang = lang ? 1 : 0;
    g.lampDirty = true;
    g.push = true;
    stateUnlock();
}

int stateTzMin() {
    stateLock();
    int v = g.cfg.tzMin;
    stateUnlock();
    return v;
}

bool stateTzManual() {
    stateLock();
    bool v = g.cfg.tzManual != 0;
    stateUnlock();
    return v;
}
