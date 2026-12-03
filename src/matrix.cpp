#include "matrix.h"

#include <stdio.h>

void visualSize(const MapConfig& map, int& w, int& h) {
    if ((map.rotation & 3) == 1 || (map.rotation & 3) == 3) {
        w = map.height;
        h = map.width;
    } else {
        w = map.width;
        h = map.height;
    }
}

int panelToIndex(const MapConfig& map, int px, int py) {
    int w = map.width;
    int h = map.height;
    if (w < 1 || h < 1 || px < 0 || py < 0 || px >= w || py >= h) return -1;
    int x = px;
    int y = py;
    if (map.corner == 1 || map.corner == 2) x = w - 1 - x;
    if (map.corner == 2 || map.corner == 3) y = h - 1 - y;
    if (map.major == 0) {
        if (map.serpentine && (y & 1)) x = w - 1 - x;
        return y * w + x;
    }
    if (map.serpentine && (x & 1)) y = h - 1 - y;
    return x * h + y;
}

static void visualToPanel(const MapConfig& map, int vx, int vy, int& px, int& py) {
    int vw = 0;
    int vh = 0;
    visualSize(map, vw, vh);
    if (map.mirror && vw > 0) vx = vw - 1 - vx;
    switch (map.rotation & 3) {
        case 0:
            px = vx;
            py = vy;
            break;
        case 1:
            px = vh - 1 - vy;
            py = vx;
            break;
        case 2:
            px = map.width - 1 - vx;
            py = map.height - 1 - vy;
            break;
        default:
            px = vy;
            py = vw - 1 - vx;
            break;
    }
}

int visualToIndex(const MapConfig& map, int vx, int vy) {
    int vw = 0;
    int vh = 0;
    visualSize(map, vw, vh);
    if (vx < 0 || vy < 0 || vx >= vw || vy >= vh) return -1;
    int px = 0;
    int py = 0;
    visualToPanel(map, vx, vy, px, py);
    return panelToIndex(map, px, py);
}

static bool expectIndex(const MapConfig& map, int px, int py, int want) {
    int got = panelToIndex(map, px, py);
    if (got == want) return true;
    printf("panel %dx%d corner %u major %u serp %u (%d,%d) got %d want %d\n",
           map.width, map.height, map.corner, map.major, map.serpentine, px, py, got, want);
    return false;
}

bool matrixSelfTest() {
    MapConfig map = {};
    map.width = 4;
    map.height = 2;
    map.corner = 0;
    map.major = 0;
    map.serpentine = 1;
    if (!expectIndex(map, 0, 0, 0) || !expectIndex(map, 3, 0, 3)) return false;
    if (!expectIndex(map, 0, 1, 7) || !expectIndex(map, 3, 1, 4)) return false;

    map.serpentine = 0;
    if (!expectIndex(map, 0, 0, 0) || !expectIndex(map, 3, 0, 3)) return false;
    if (!expectIndex(map, 0, 1, 4) || !expectIndex(map, 3, 1, 7)) return false;

    map.corner = 1;
    if (!expectIndex(map, 3, 0, 0) || !expectIndex(map, 0, 0, 3)) return false;
    if (!expectIndex(map, 3, 1, 4) || !expectIndex(map, 0, 1, 7)) return false;

    map.corner = 3;
    map.serpentine = 1;
    if (!expectIndex(map, 0, 1, 0) || !expectIndex(map, 3, 1, 3)) return false;
    if (!expectIndex(map, 0, 0, 7) || !expectIndex(map, 3, 0, 4)) return false;

    map.corner = 0;
    map.major = 1;
    map.serpentine = 0;
    if (!expectIndex(map, 0, 0, 0) || !expectIndex(map, 0, 1, 1)) return false;
    if (!expectIndex(map, 1, 0, 2) || !expectIndex(map, 3, 1, 7)) return false;

    map.serpentine = 1;
    if (!expectIndex(map, 1, 0, 3) || !expectIndex(map, 1, 1, 2)) return false;
    if (!expectIndex(map, 3, 0, 7) || !expectIndex(map, 3, 1, 6)) return false;

    map.major = 0;
    map.serpentine = 0;
    map.rotation = 2;
    map.mirror = 0;
    if (visualToIndex(map, 0, 0) != 7) {
        printf("rot180 visual origin got %d\n", visualToIndex(map, 0, 0));
        return false;
    }

    map.rotation = 1;
    if (visualToIndex(map, 0, 0) != 3 || visualToIndex(map, 0, 3) != 0) {
        printf("rot90 got %d %d\n", visualToIndex(map, 0, 0), visualToIndex(map, 0, 3));
        return false;
    }

    int n = map.width * map.height;
    bool seen[8] = {};
    map.rotation = 0;
    for (int y = 0; y < map.height; y++) {
        for (int x = 0; x < map.width; x++) {
            int idx = panelToIndex(map, x, y);
            if (idx < 0 || idx >= n || seen[idx]) {
                printf("duplicate or bad index %d\n", idx);
                return false;
            }
            seen[idx] = true;
        }
    }
    return true;
}
