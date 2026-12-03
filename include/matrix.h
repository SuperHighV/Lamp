#pragma once

#include <stdint.h>

struct MapConfig {
    uint16_t width;
    uint16_t height;
    uint8_t corner;
    uint8_t major;
    uint8_t serpentine;
    uint8_t rotation;
    uint8_t mirror;
};

void visualSize(const MapConfig& map, int& w, int& h);
int visualToIndex(const MapConfig& map, int vx, int vy);
int panelToIndex(const MapConfig& map, int px, int py);
bool matrixSelfTest();
