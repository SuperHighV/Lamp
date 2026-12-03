#include "leds.h"

#include "effects.h"
#include "net.h"

#include <Adafruit_NeoPixel.h>
#include <Arduino.h>
#include <new>
#include <string.h>

namespace {

Adafruit_NeoPixel* strip = nullptr;
Adafruit_NeoPixel* status = nullptr;
alignas(Adafruit_NeoPixel) uint8_t stripStore[sizeof(Adafruit_NeoPixel)];
alignas(Adafruit_NeoPixel) uint8_t statusStore[sizeof(Adafruit_NeoPixel)];
RGB frame[MAX_LEDS];
uint8_t builtPin = 255;
uint8_t builtOrder = 255;
uint8_t builtChip = 255;
uint16_t builtCount = 0;
bool ota = false;
bool held = false;
uint32_t heldMs = 0;
uint32_t greenUntil = 0;
uint32_t nextStatus = 0;
const char* seenPhase = "";

uint16_t neoOrder(uint8_t order) {
    switch (order) {
        case ORD_RGB: return NEO_RGB;
        case ORD_BGR: return NEO_BGR;
        case ORD_RBG: return NEO_RBG;
        case ORD_GBR: return NEO_GBR;
        case ORD_BRG: return NEO_BRG;
        case ORD_GRBW: return NEO_GRBW;
        case ORD_RGBW: return NEO_RGBW;
        case ORD_BGRW: return NEO_BGRW;
        default: return NEO_GRB;
    }
}

bool rgbwOrder(uint8_t order) { return order >= ORD_GRBW; }

void destroyStrip() {
    if (!strip) return;
    strip->~Adafruit_NeoPixel();
    strip = nullptr;
}

void rebuild(const FxSnap& snap) {
    uint16_t count = snap.map.width * snap.map.height;
    if (count < 1) count = 1;
    if (count > MAX_LEDS) count = MAX_LEDS;
    if (strip && builtPin == snap.pin && builtOrder == snap.order && builtChip == snap.chip && builtCount == count) {
        return;
    }
    if (strip && count < builtCount) {
        strip->clear();
        strip->show();
    }
    destroyStrip();
    pinMode(snap.pin, OUTPUT);
    digitalWrite(snap.pin, LOW);
    strip = new (stripStore) Adafruit_NeoPixel(count, snap.pin, neoOrder(snap.order) + NEO_KHZ800);
    strip->begin();
    strip->clear();
    strip->show();
    builtPin = snap.pin;
    builtOrder = snap.order;
    builtChip = snap.chip;
    builtCount = count;
    Serial.printf("strip pin %u count %u order %u\n", snap.pin, count, snap.order);
}

uint8_t min3(uint8_t a, uint8_t b, uint8_t c) {
    uint8_t m = a < b ? a : b;
    return m < c ? m : c;
}

void showFrame(const FxSnap& snap) {
    if (!strip) return;
    int count = snap.map.width * snap.map.height;
    if (count > MAX_LEDS) count = MAX_LEDS;
    if (count > (int)strip->numPixels()) count = strip->numPixels();
    bool useW = rgbwOrder(snap.order);
    bool autoW = useW && snap.whiteMode == 0;
    int paths = (useW && autoW) ? 4 : 3;
    uint32_t per = snap.maPerLed / (uint32_t)paths;
    if (per == 0) per = 1;
    uint32_t sum = 0;
    for (int i = 0; i < count; i++) {
        RGB c = frame[i];
        uint8_t w = autoW ? min3(c.r, c.g, c.b) : 0;
        if (autoW) sum += (uint32_t)(c.r - w) + (c.g - w) + (c.b - w) + w;
        else sum += (uint32_t)c.r + c.g + c.b;
    }
    uint32_t scale = 255;
    if (snap.currentMa > 0 && sum > 0) {
        uint64_t used = (uint64_t)sum * per;
        uint64_t budget = (uint64_t)snap.currentMa * 255ULL;
        if (used > budget) scale = (uint32_t)(budget * 255ULL / used);
    }
    for (int i = 0; i < count; i++) {
        RGB c = frame[i];
        c.r = (uint8_t)((uint16_t)c.r * scale / 255);
        c.g = (uint8_t)((uint16_t)c.g * scale / 255);
        c.b = (uint8_t)((uint16_t)c.b * scale / 255);
        if (useW) {
            uint8_t w = autoW ? min3(c.r, c.g, c.b) : 0;
            if (autoW) {
                c.r = (uint8_t)(c.r - w);
                c.g = (uint8_t)(c.g - w);
                c.b = (uint8_t)(c.b - w);
            }
            strip->setPixelColor(i, c.r, c.g, c.b, w);
        } else {
            strip->setPixelColor(i, c.r, c.g, c.b);
        }
    }
    strip->show();
}

void paintStatus() {
    if (!status) return;
    if (ota) {
        bool on = (millis() / 180) & 1;
        status->setPixelColor(0, on ? status->Color(80, 0, 80) : 0);
        return;
    }
    if (held && heldMs > 400) {
        uint8_t bri = (uint8_t)(heldMs > 5000 ? 80 : 20 + heldMs / 80);
        status->setPixelColor(0, status->Color(bri, 0, 0));
        return;
    }
    const char* phase = netPhaseName();
    if (strcmp(phase, seenPhase) != 0) {
        if (strcmp(phase, "sta") == 0) greenUntil = millis() + 4000;
        seenPhase = phase;
    }
    bool blink = (millis() / 350) & 1;
    if (strcmp(phase, "portal") == 0) {
        status->setPixelColor(0, status->Color(0, 0, 50));
    } else if (strcmp(phase, "direct") == 0) {
        status->setPixelColor(0, status->Color(0, 30, 40));
    } else if (strcmp(phase, "connecting") == 0) {
        status->setPixelColor(0, blink ? status->Color(50, 40, 0) : 0);
    } else if (strcmp(phase, "fallback") == 0) {
        status->setPixelColor(0, blink ? status->Color(50, 18, 0) : 0);
    } else if ((int32_t)(greenUntil - millis()) > 0) {
        status->setPixelColor(0, status->Color(0, 40, 0));
    } else {
        status->setPixelColor(0, 0);
    }
}

}  // namespace

void ledsInit() {
    pinMode(PIN_DATA_DEFAULT, OUTPUT);
    digitalWrite(PIN_DATA_DEFAULT, LOW);
    status = new (statusStore) Adafruit_NeoPixel(1, PIN_STATUS, NEO_GRB + NEO_KHZ800);
    status->begin();
    status->clear();
    status->show();
    FxSnap snap;
    stateFillSnap(snap);
    rebuild(snap);
}

void ledsSetOta(bool active) { ota = active; }

void ledsHoldPreview(bool isHeld, uint32_t ms) {
    held = isHeld;
    heldMs = ms;
}

void ledsPoll(const FxSnap& snap, bool draw) {
    if (!ota && draw) {
        rebuild(snap);
        int count = snap.map.width * snap.map.height;
        if (count < 1) count = 1;
        if (count > MAX_LEDS) count = MAX_LEDS;
        bool light = snap.power || snap.sunriseRun || snap.sunriseHold || snap.nightRun;
        if (!light) memset(frame, 0, sizeof(RGB) * (size_t)count);
        else effectsRender(snap, frame, count);
        showFrame(snap);
    }
    uint32_t now = millis();
    if ((int32_t)(now - nextStatus) >= 0) {
        nextStatus = now + 80;
        paintStatus();
        if (status) status->show();
    }
}
