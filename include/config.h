#pragma once

#include <stdint.h>

static constexpr char FW_VERSION[] = "1.0.0";
static constexpr int MAX_LEDS = 512;
static constexpr int PIN_DATA_DEFAULT = 21;
static constexpr int PIN_STATUS = 48;
static constexpr int PIN_BUTTON = 0;
static constexpr int PRESET_COUNT = 20;
static constexpr int CUSTOM_PAL_COUNT = 16;
static constexpr int BUILTIN_PAL_COUNT = 12;
static constexpr int PAL_COUNT = BUILTIN_PAL_COUNT + CUSTOM_PAL_COUNT;
static constexpr int SCHED_COUNT = 8;
static constexpr int FX_COUNT = 20;

static constexpr char DEFAULT_USER[] = "Lamp_mx";
static constexpr char DEFAULT_PASS[] = "Led_y_strip_2308";

enum Chip : uint8_t { CHIP_WS2812B = 0, CHIP_WS2815 = 1, CHIP_SK6812 = 2 };
enum ColorOrder : uint8_t {
    ORD_GRB = 0,
    ORD_RGB,
    ORD_BGR,
    ORD_RBG,
    ORD_GBR,
    ORD_BRG,
    ORD_GRBW,
    ORD_RGBW,
    ORD_BGRW,
    ORD_COUNT
};

enum WifiMode : uint8_t { WIFI_PORTAL = 0, WIFI_STA = 1, WIFI_DIRECT = 2 };
enum SchedAct : uint8_t { SCHED_OFF = 0, SCHED_ON = 1, SCHED_SUNRISE = 2, SCHED_NIGHT = 3 };

inline bool pinAllowed(int pin) {
    if (pin < 1 || pin > 42) return false;
    switch (pin) {
        case 3:
        case 19:
        case 20:
        case 26:
        case 27:
        case 28:
        case 29:
        case 30:
        case 31:
        case 32:
            return false;
        default:
            return true;
    }
}
