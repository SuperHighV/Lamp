#pragma once

#include <stdint.h>

struct RGB {
    uint8_t r;
    uint8_t g;
    uint8_t b;
};

struct PalStop {
    uint8_t pos;
    uint8_t r;
    uint8_t g;
    uint8_t b;
};

struct PaletteView {
    uint8_t count;
    PalStop stops[8];
};

const char* paletteKey(int index);
RGB paletteColor(const PaletteView& pal, uint8_t index);
void builtinPalette(int index, PaletteView& out);
