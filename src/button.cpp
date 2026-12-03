#include "button.h"

#include "config.h"
#include "state.h"

#include <Arduino.h>

namespace {

bool rawDown = false;
bool stableDown = false;
bool longFired = false;
bool rebootArmed = false;
uint32_t lastChange = 0;
uint32_t pressedAt = 0;

}  // namespace

void buttonInit() {
    pinMode(PIN_BUTTON, INPUT_PULLUP);
    delay(10);
    rawDown = stableDown = digitalRead(PIN_BUTTON) == LOW;
    lastChange = millis();
}

void buttonPoll() {
    if (rebootArmed) {
        if (digitalRead(PIN_BUTTON) == HIGH) {
            Serial.println("button released, reboot into portal");
            delay(80);
            ESP.restart();
        }
        return;
    }
    bool down = digitalRead(PIN_BUTTON) == LOW;
    uint32_t now = millis();
    if (down != rawDown) {
        rawDown = down;
        lastChange = now;
    }
    if (now - lastChange < 40) return;
    if (stableDown != down) {
        stableDown = down;
        if (stableDown) {
            pressedAt = now;
            longFired = false;
        } else if (!longFired && now - pressedAt > 40 && now - pressedAt < 5000) {
            stateTogglePower();
            Serial.println("button power");
        }
    }
    if (stableDown && !longFired && now - pressedAt >= 5000) {
        longFired = true;
        // GPIO0 is a strap pin: restarting while it is held enters the ROM download mode.
        rebootArmed = true;
        stateResetWifiAndAuth();
        Serial.println("WiFi reset armed, release BOOT to reboot");
    }
}

bool buttonHeld() { return stableDown || rebootArmed; }

uint32_t buttonHeldMs() {
    if (!stableDown && !rebootArmed) return 0;
    return millis() - pressedAt;
}
