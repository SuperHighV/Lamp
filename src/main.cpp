#include <Arduino.h>

#include "button.h"
#include "config.h"
#include "leds.h"
#include "matrix.h"
#include "net.h"
#include "state.h"
#include "web.h"

static uint32_t nextFrame = 0;

void setup() {
    Serial.begin(115200);
    delay(300);
    Serial.printf("\nLamp %s\n", FW_VERSION);
    if (!matrixSelfTest()) Serial.println("matrix self-test FAILED");
    else Serial.println("matrix self-test ok");
    stateInit();
    buttonInit();
    ledsInit();
    netInit();
    webInit();
    nextFrame = millis();
    Serial.printf("ready, heap %u\n", (unsigned)ESP.getFreeHeap());
}

void loop() {
    buttonPoll();
    netPoll();
    webPoll();
    bool ota = webOtaActive();
    if (!ota) {
        statePollSchedule();
        stateFlushPoll();
    }
    uint32_t now = millis();
    bool draw = !ota && (int32_t)(now - nextFrame) >= 0;
    if (draw) nextFrame = now + 33;
    FxSnap snap;
    stateFillSnap(snap);
    ledsSetOta(ota);
    ledsHoldPreview(buttonHeld(), buttonHeldMs());
    ledsPoll(snap, draw);
    if (ota) delay(10);
}
