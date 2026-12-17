#include "palettes.h"

struct BuiltinPal {
    const char* key;
    uint8_t count;
    PalStop stops[8];
};

static const BuiltinPal kBuiltin[12] = {
    {"rainbow", 6, {{0, 255, 0, 0}, {42, 255, 140, 0}, {85, 255, 255, 0}, {128, 0, 255, 0}, {170, 0, 90, 255}, {213, 160, 0, 255}}},
    {"rainbow_stripe", 8, {{0, 255, 0, 0}, {32, 255, 0, 0}, {40, 0, 255, 0}, {72, 0, 255, 0}, {80, 0, 0, 255}, {112, 0, 0, 255}, {128, 255, 255, 0}, {255, 255, 0, 0}}},
    {"party", 5, {{0, 255, 0, 80}, {64, 0, 255, 180}, {128, 80, 0, 255}, {192, 255, 40, 0}, {255, 255, 0, 160}}},
    {"ocean", 4, {{0, 0, 20, 40}, {80, 0, 80, 140}, {160, 0, 160, 180}, {255, 180, 255, 255}}},
    {"forest", 4, {{0, 0, 30, 0}, {80, 0, 120, 10}, {160, 40, 180, 0}, {255, 180, 255, 40}}},
    {"lava", 4, {{0, 0, 0, 0}, {80, 120, 0, 0}, {170, 255, 50, 0}, {255, 255, 200, 40}}},
    {"heat", 4, {{0, 0, 0, 0}, {90, 180, 0, 0}, {180, 255, 120, 0}, {255, 255, 255, 180}}},
    {"cloud", 3, {{0, 10, 20, 50}, {128, 80, 100, 140}, {255, 220, 230, 255}}},
    {"sunset", 4, {{0, 40, 0, 60}, {80, 180, 20, 40}, {160, 255, 90, 20}, {255, 255, 200, 120}}},
    {"ice", 3, {{0, 0, 20, 40}, {128, 80, 180, 255}, {255, 220, 255, 255}}},
    {"aurora", 4, {{0, 0, 40, 20}, {80, 0, 180, 80}, {160, 40, 255, 180}, {255, 180, 80, 255}}},
    {"candy", 4, {{0, 255, 40, 80}, {85, 255, 180, 40}, {170, 80, 180, 255}, {255, 255, 80, 160}}},
};

const char* paletteKey(int index) {
    if (index < 0 || index >= 12) return "custom";
    return kBuiltin[index].key;
}

void builtinPalette(int index, PaletteView& out) {
    if (index < 0 || index >= 12) index = 0;
    out.count = kBuiltin[index].count;
    for (uint8_t i = 0; i < 8; i++) {
        out.stops[i] = (i < out.count) ? kBuiltin[index].stops[i] : PalStop{255, 0, 0, 0};
    }
}

static uint8_t lerp8(uint8_t a, uint8_t b, uint8_t t) {
    return a + (uint8_t)(((int)b - (int)a) * t / 255);
}

RGB paletteColor(const PaletteView& pal, uint8_t index) {
    if (pal.count == 0) return RGB{0, 0, 0};
    if (pal.count == 1) return RGB{pal.stops[0].r, pal.stops[0].g, pal.stops[0].b};
    for (uint8_t i = 0; i + 1 < pal.count; i++) {
        const PalStop& a = pal.stops[i];
        const PalStop& b = pal.stops[i + 1];
        if (index >= a.pos && index <= b.pos) {
            uint8_t span = (uint8_t)(b.pos - a.pos);
            uint8_t t = span ? (uint8_t)((uint16_t)(index - a.pos) * 255 / span) : 0;
            return RGB{lerp8(a.r, b.r, t), lerp8(a.g, b.g, t), lerp8(a.b, b.b, t)};
        }
    }
    const PalStop& first = pal.stops[0];
    const PalStop& last = pal.stops[pal.count - 1];
    uint16_t span = (uint16_t)(256 - last.pos + first.pos);
    if (span == 0) return RGB{first.r, first.g, first.b};
    uint16_t dist = index >= last.pos ? (uint16_t)(index - last.pos) : (uint16_t)(256 - last.pos + index);
    uint8_t t = (uint8_t)(dist * 255 / span);
    return RGB{lerp8(last.r, first.r, t), lerp8(last.g, first.g, t), lerp8(last.b, first.b, t)};
}
