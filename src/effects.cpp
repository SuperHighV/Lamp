#include "effects.h"

#include <Arduino.h>
#include <math.h>
#include <string.h>

namespace {

const char* kKeys[FX_COUNT] = {
    "solid", "gradient", "rainbow", "rainbow_run", "wipe", "theater", "breathe", "meteor",
    "plasma", "noise", "twinkle", "sparkle", "fire", "fire2d", "fireworks", "confetti",
    "waves", "ripple", "comet", "bpm",
};

const uint8_t kPerm[256] = {
    151, 160, 137, 91, 90, 15, 131, 13, 201, 95, 96, 53, 194, 233, 7, 225,
    140, 36, 103, 30, 69, 142, 8, 99, 37, 240, 21, 10, 23, 190, 6, 148,
    247, 120, 234, 75, 0, 26, 197, 62, 94, 252, 219, 203, 117, 35, 11, 32,
    57, 177, 33, 88, 237, 149, 56, 87, 174, 20, 125, 136, 171, 168, 68, 175,
    74, 165, 71, 134, 139, 48, 27, 166, 77, 146, 158, 231, 83, 111, 229, 122,
    60, 211, 133, 230, 220, 105, 92, 41, 55, 46, 245, 40, 244, 102, 143, 54,
    65, 25, 63, 161, 1, 216, 80, 73, 209, 76, 132, 187, 208, 89, 18, 169,
    200, 196, 135, 130, 116, 188, 159, 86, 164, 100, 109, 198, 173, 186, 3, 64,
    52, 217, 226, 250, 124, 123, 5, 202, 38, 147, 118, 126, 255, 82, 85, 212,
    207, 206, 59, 227, 47, 16, 58, 17, 182, 189, 28, 42, 223, 183, 170, 213,
    119, 248, 152, 2, 44, 154, 163, 70, 221, 153, 101, 155, 167, 43, 172, 9,
    129, 22, 39, 253, 19, 98, 108, 110, 79, 113, 224, 232, 178, 185, 112, 104,
    218, 246, 97, 228, 251, 34, 242, 193, 238, 210, 144, 12, 191, 179, 162, 241,
    81, 51, 145, 235, 249, 14, 239, 107, 49, 192, 214, 31, 181, 199, 106, 157,
    184, 84, 204, 176, 115, 121, 50, 45, 127, 4, 150, 254, 138, 236, 205, 93,
    222, 114, 67, 29, 24, 72, 243, 141, 128, 195, 78, 66, 215, 61, 156, 180,
};

uint32_t rngState = 0xA5A5u;
uint32_t animMs = 0;
uint32_t lastWall = 0;
uint8_t heat[MAX_LEDS];
uint8_t lastFx = 255;
uint32_t lastGen = 0;

struct Shot {
    float x;
    float y;
    float vx;
    float vy;
    uint8_t life;
    uint8_t hue;
    uint8_t on;
};

struct Ripple {
    float x;
    float y;
    float r;
    uint8_t hue;
    uint8_t on;
};

Shot shots[24];
Ripple ripples[4];

uint32_t rnd() {
    rngState ^= rngState << 13;
    rngState ^= rngState >> 17;
    rngState ^= rngState << 5;
    if (rngState == 0) rngState = 1;
    return rngState;
}

uint8_t scale8(uint8_t v, uint8_t s) { return (uint8_t)((uint16_t)v * s / 255); }

RGB scaleRgb(RGB c, uint8_t s) { return RGB{scale8(c.r, s), scale8(c.g, s), scale8(c.b, s)}; }

RGB lerpRgb(RGB a, RGB b, uint16_t t) {
    return RGB{
        (uint8_t)(a.r + ((int)b.r - (int)a.r) * (int)t / 255),
        (uint8_t)(a.g + ((int)b.g - (int)a.g) * (int)t / 255),
        (uint8_t)(a.b + ((int)b.b - (int)a.b) * (int)t / 255),
    };
}

RGB hueRgb(uint8_t hue) {
    if (hue < 85) return RGB{(uint8_t)(255 - hue * 3), (uint8_t)(hue * 3), 0};
    if (hue < 170) {
        hue = (uint8_t)(hue - 85);
        return RGB{0, (uint8_t)(255 - hue * 3), (uint8_t)(hue * 3)};
    }
    hue = (uint8_t)(hue - 170);
    return RGB{(uint8_t)(hue * 3), 0, (uint8_t)(255 - hue * 3)};
}

RGB pal(const FxSnap& s, uint8_t index) { return paletteColor(s.pal, index); }

void plot(const FxSnap& s, RGB* px, int n, int vx, int vy, RGB c) {
    int idx = visualToIndex(s.map, vx, vy);
    if (idx < 0 || idx >= n) return;
    px[idx] = c;
}

void fill(const FxSnap& s, RGB* px, int n, int vw, int vh, RGB c) {
    for (int y = 0; y < vh; y++) {
        for (int x = 0; x < vw; x++) plot(s, px, n, x, y, c);
    }
}

void fadeAll(RGB* px, int n, uint8_t keep) {
    for (int i = 0; i < n; i++) px[i] = scaleRgb(px[i], keep);
}

void advance(uint8_t speed) {
    uint32_t now = millis();
    uint32_t dt = now - lastWall;
    lastWall = now;
    if (dt > 200) dt = 200;
    animMs += dt * (20u + speed) / 48u;
}

bool trail(uint8_t fx) {
    return fx == 10 || fx == 11 || fx == 14 || fx == 15 || fx == 17;
}

void fxSolid(const FxSnap& s, RGB* px, int n, int vw, int vh) { fill(s, px, n, vw, vh, s.c1); }

void fxGradient(const FxSnap& s, RGB* px, int n, int vw, int vh) {
    int total = vw * vh;
    if (total < 1) return;
    uint8_t shift = (uint8_t)(animMs / 12);
    for (int i = 0; i < total; i++) {
        uint8_t t = (uint8_t)((i * 255 / total + shift) & 255);
        RGB c = t < 128 ? lerpRgb(s.c1, s.c2, (uint16_t)t * 2) : lerpRgb(s.c2, s.c3, (uint16_t)(t - 128) * 2);
        plot(s, px, n, i % vw, i / vw, c);
    }
}

void fxRainbow(const FxSnap& s, RGB* px, int n, int vw, int vh, bool run) {
    int total = vw * vh;
    if (total < 1) return;
    uint8_t shift = run ? (uint8_t)(animMs / 8) : (uint8_t)(animMs / 40);
    for (int i = 0; i < total; i++) {
        uint8_t hue = (uint8_t)(i * 256 / total + shift);
        plot(s, px, n, i % vw, i / vw, hueRgb(hue));
    }
}

void fxWipe(const FxSnap& s, RGB* px, int n, int vw, int vh) {
    int total = vw * vh;
    if (total < 1) return;
    int span = total * 2;
    int pos = (int)((animMs / 8) % (uint32_t)span);
    for (int i = 0; i < total; i++) {
        bool on = pos < total ? i < pos : i >= (pos - total);
        plot(s, px, n, i % vw, i / vw, on ? pal(s, (uint8_t)(i * 255 / total)) : RGB{0, 0, 0});
    }
}

void fxTheater(const FxSnap& s, RGB* px, int n, int vw, int vh) {
    int total = vw * vh;
    int offset = (int)((animMs / 70) % 3);
    for (int i = 0; i < total; i++) {
        RGB c = (i % 3) == offset ? pal(s, (uint8_t)(i * 16)) : RGB{0, 0, 0};
        plot(s, px, n, i % vw, i / vw, c);
    }
}

void fxBreathe(const FxSnap& s, RGB* px, int n, int vw, int vh) {
    float w = sinf(animMs / 450.0f);
    uint8_t bri = (uint8_t)((w * 0.5f + 0.5f) * 255);
    fill(s, px, n, vw, vh, scaleRgb(pal(s, (uint8_t)(animMs / 20)), bri));
}

void fxMeteor(const FxSnap& s, RGB* px, int n, int vw, int vh) {
    int total = vw * vh;
    if (total < 1) return;
    int tail = 4 + s.intensity / 16;
    int span = total + tail;
    int head = (int)((animMs / 6) % (uint32_t)span);
    for (int i = 0; i < total; i++) {
        int dist = head - i;
        RGB c{0, 0, 0};
        if (dist >= 0 && dist < tail) {
            uint8_t bri = (uint8_t)(255 - dist * 255 / tail);
            c = scaleRgb(pal(s, (uint8_t)i), bri);
        } else if ((rnd() & 255) < s.intensity / 12) {
            c = scaleRgb(pal(s, (uint8_t)rnd()), 40);
        }
        plot(s, px, n, i % vw, i / vw, c);
    }
}

void fxComet(const FxSnap& s, RGB* px, int n, int vw, int vh) {
    int total = vw * vh;
    if (total < 1) return;
    int tail = 6 + s.intensity / 10;
    int head = (int)((animMs / 5) % (uint32_t)total);
    for (int i = 0; i < total; i++) {
        int dist = (head - i + total) % total;
        uint8_t bri = dist < tail ? (uint8_t)(255 - dist * 255 / tail) : 0;
        plot(s, px, n, i % vw, i / vw, scaleRgb(pal(s, (uint8_t)(head * 4)), bri));
    }
}

void fxPlasma(const FxSnap& s, RGB* px, int n, int vw, int vh) {
    float t = animMs / 700.0f;
    for (int y = 0; y < vh; y++) {
        for (int x = 0; x < vw; x++) {
            float v = sinf(x * 0.45f + t) + sinf(y * 0.5f - t * 0.8f) + sinf((x + y) * 0.35f + t * 0.4f);
            uint8_t idx = (uint8_t)((v + 3.0f) * 42.0f);
            plot(s, px, n, x, y, pal(s, idx));
        }
    }
}

float fade(float t) { return t * t * t * (t * (t * 6.0f - 15.0f) + 10.0f); }

float grad(uint8_t h, float x, float y, float z) {
    h &= 15;
    float u = h < 8 ? x : y;
    float v = h < 4 ? y : ((h == 12 || h == 14) ? x : z);
    return ((h & 1) ? -u : u) + ((h & 2) ? -v : v);
}

uint8_t perm(int i) { return kPerm[i & 255]; }

float noise3(float x, float y, float z) {
    int x0 = (int)floorf(x);
    int y0 = (int)floorf(y);
    int z0 = (int)floorf(z);
    float xf = x - floorf(x);
    float yf = y - floorf(y);
    float zf = z - floorf(z);
    float u = fade(xf);
    float v = fade(yf);
    float w = fade(zf);
    int a = perm(x0) + y0;
    int b = perm(x0 + 1) + y0;
    int aa = perm(a) + z0;
    int ab = perm(a + 1) + z0;
    int ba = perm(b) + z0;
    int bb = perm(b + 1) + z0;
    float x1 = grad(perm(aa), xf, yf, zf);
    float x2 = grad(perm(ba), xf - 1, yf, zf);
    float y1 = x1 + u * (x2 - x1);
    x1 = grad(perm(ab), xf, yf - 1, zf);
    x2 = grad(perm(bb), xf - 1, yf - 1, zf);
    float y2 = x1 + u * (x2 - x1);
    float z1 = y1 + v * (y2 - y1);
    x1 = grad(perm(aa + 1), xf, yf, zf - 1);
    x2 = grad(perm(ba + 1), xf - 1, yf, zf - 1);
    y1 = x1 + u * (x2 - x1);
    x1 = grad(perm(ab + 1), xf, yf - 1, zf - 1);
    x2 = grad(perm(bb + 1), xf - 1, yf - 1, zf - 1);
    y2 = x1 + u * (x2 - x1);
    float z2 = y1 + v * (y2 - y1);
    return z1 + w * (z2 - z1);
}

void fxNoise(const FxSnap& s, RGB* px, int n, int vw, int vh) {
    float z = animMs / 800.0f;
    float scale = 0.08f + (255 - s.intensity) / 900.0f;
    for (int y = 0; y < vh; y++) {
        for (int x = 0; x < vw; x++) {
            float v = noise3(x * scale, y * scale, z);
            int idx = (int)((v * 0.5f + 0.5f) * 255.0f);
            if (idx < 0) idx = 0;
            if (idx > 255) idx = 255;
            plot(s, px, n, x, y, pal(s, (uint8_t)idx));
        }
    }
}

void fxTwinkle(const FxSnap& s, RGB* px, int n, int vw, int vh) {
    fadeAll(px, n, 220);
    int sparks = 1 + s.intensity / 28;
    for (int i = 0; i < sparks; i++) {
        int x = (int)(rnd() % (uint32_t)vw);
        int y = (int)(rnd() % (uint32_t)vh);
        plot(s, px, n, x, y, pal(s, (uint8_t)rnd()));
    }
}

void fxSparkle(const FxSnap& s, RGB* px, int n, int vw, int vh) {
    fadeAll(px, n, 140);
    if ((rnd() & 255) < 40 + s.intensity / 2) {
        plot(s, px, n, (int)(rnd() % (uint32_t)vw), (int)(rnd() % (uint32_t)vh), pal(s, (uint8_t)rnd()));
    }
}

void fxConfetti(const FxSnap& s, RGB* px, int n, int vw, int vh) {
    fadeAll(px, n, 246);
    int sparks = 1 + s.intensity / 40;
    for (int i = 0; i < sparks; i++) {
        plot(s, px, n, (int)(rnd() % (uint32_t)vw), (int)(rnd() % (uint32_t)vh), pal(s, (uint8_t)rnd()));
    }
}

void fxFire(const FxSnap& s, RGB* px, int n, int vw, int vh) {
    int total = vw * vh;
    if (total < 2) return;
    uint8_t cooling = (uint8_t)(12 + (255 - s.intensity) / 5);
    for (int i = 0; i < total; i++) {
        uint8_t cool = (uint8_t)(rnd() % (cooling + 2));
        heat[i] = heat[i] > cool ? heat[i] - cool : 0;
    }
    for (int i = total - 1; i >= 2; i--) {
        heat[i] = (uint8_t)((heat[i - 1] + heat[i - 2] + heat[i - 2]) / 3);
    }
    if ((rnd() & 255) < 80 + s.intensity / 3) {
        int base = (int)(rnd() % (total > 6 ? 6 : (uint32_t)total));
        heat[base] = (uint8_t)(160 + rnd() % 95);
    }
    for (int i = 0; i < total; i++) plot(s, px, n, i % vw, i / vw, pal(s, heat[i]));
}

void fxFire2d(const FxSnap& s, RGB* px, int n, int vw, int vh) {
    if (vw < 1 || vh < 1) return;
    uint8_t cooling = (uint8_t)(10 + (255 - s.intensity) / 8);
    for (int i = 0; i < vw * vh && i < MAX_LEDS; i++) {
        uint8_t cool = (uint8_t)(rnd() % (cooling + 2));
        heat[i] = heat[i] > cool ? heat[i] - cool : 0;
    }
    for (int y = 0; y < vh - 1; y++) {
        for (int x = 0; x < vw; x++) {
            int left = x == 0 ? 0 : x - 1;
            int right = x == vw - 1 ? x : x + 1;
            int sum = heat[(y + 1) * vw + x] + heat[(y + 1) * vw + left] + heat[(y + 1) * vw + right];
            heat[y * vw + x] = (uint8_t)(sum / 3);
        }
    }
    for (int x = 0; x < vw; x++) {
        if ((rnd() & 255) < 50 + s.intensity / 3) {
            heat[(vh - 1) * vw + x] = (uint8_t)(170 + rnd() % 85);
        }
    }
    for (int y = 0; y < vh; y++) {
        for (int x = 0; x < vw; x++) plot(s, px, n, x, y, pal(s, heat[y * vw + x]));
    }
}

void fxFireworks(const FxSnap& s, RGB* px, int n, int vw, int vh) {
    fadeAll(px, n, 210);
    if ((rnd() & 255) < 20 + s.intensity / 8) {
        for (int i = 0; i < 24; i++) {
            if (shots[i].on) continue;
            shots[i].on = 1;
            shots[i].x = (float)(rnd() % (uint32_t)vw);
            shots[i].y = (float)(vh - 1);
            shots[i].vx = ((int)(rnd() % 200) - 100) / 80.0f;
            shots[i].vy = -(0.35f + (rnd() % 100) / 120.0f + s.speed / 500.0f);
            shots[i].life = (uint8_t)(18 + rnd() % 20);
            shots[i].hue = (uint8_t)rnd();
            break;
        }
    }
    for (int i = 0; i < 24; i++) {
        Shot& p = shots[i];
        if (!p.on) continue;
        p.x += p.vx;
        p.y += p.vy;
        p.vy += 0.035f;
        if (p.life > 0) p.life--;
        if (p.life == 0 || p.x < 0 || p.y < 0 || p.x >= vw || p.y >= vh) {
            p.on = 0;
            continue;
        }
        plot(s, px, n, (int)p.x, (int)p.y, pal(s, p.hue));
    }
}

void fxWaves(const FxSnap& s, RGB* px, int n, int vw, int vh) {
    float t = animMs / 500.0f;
    for (int y = 0; y < vh; y++) {
        for (int x = 0; x < vw; x++) {
            float v = sinf(x * 0.35f + t) + sinf(y * 0.28f - t);
            uint8_t idx = (uint8_t)((v + 2.0f) * 60.0f);
            plot(s, px, n, x, y, pal(s, idx));
        }
    }
}

void fxRipple(const FxSnap& s, RGB* px, int n, int vw, int vh) {
    fadeAll(px, n, 228);
    if ((rnd() & 255) < 12 + s.intensity / 10) {
        for (int i = 0; i < 4; i++) {
            if (ripples[i].on) continue;
            ripples[i].on = 1;
            ripples[i].x = (float)(rnd() % (uint32_t)vw);
            ripples[i].y = (float)(rnd() % (uint32_t)vh);
            ripples[i].r = 0;
            ripples[i].hue = (uint8_t)rnd();
            break;
        }
    }
    float grow = 0.08f + s.speed / 900.0f;
    for (int i = 0; i < 4; i++) {
        Ripple& r = ripples[i];
        if (!r.on) continue;
        r.r += grow;
        if (r.r > vw + vh) {
            r.on = 0;
            continue;
        }
        for (int y = 0; y < vh; y++) {
            for (int x = 0; x < vw; x++) {
                float dx = x - r.x;
                float dy = y - r.y;
                float d = sqrtf(dx * dx + dy * dy);
                if (fabsf(d - r.r) < 0.8f) plot(s, px, n, x, y, pal(s, r.hue));
            }
        }
    }
}

void fxBpm(const FxSnap& s, RGB* px, int n, int vw, int vh) {
    float w = sinf(animMs / (180.0f + (255 - s.speed)));
    uint8_t bri = (uint8_t)(80 + (w * 0.5f + 0.5f) * 175);
    uint8_t idx = (uint8_t)(animMs / 16);
    fill(s, px, n, vw, vh, scaleRgb(pal(s, idx), bri));
}

void drawEffect(const FxSnap& s, RGB* px, int n, int vw, int vh) {
    switch (s.effect) {
        case 1: fxGradient(s, px, n, vw, vh); break;
        case 2: fxRainbow(s, px, n, vw, vh, false); break;
        case 3: fxRainbow(s, px, n, vw, vh, true); break;
        case 4: fxWipe(s, px, n, vw, vh); break;
        case 5: fxTheater(s, px, n, vw, vh); break;
        case 6: fxBreathe(s, px, n, vw, vh); break;
        case 7: fxMeteor(s, px, n, vw, vh); break;
        case 8: fxPlasma(s, px, n, vw, vh); break;
        case 9: fxNoise(s, px, n, vw, vh); break;
        case 10: fxTwinkle(s, px, n, vw, vh); break;
        case 11: fxSparkle(s, px, n, vw, vh); break;
        case 12: fxFire(s, px, n, vw, vh); break;
        case 13: fxFire2d(s, px, n, vw, vh); break;
        case 14: fxFireworks(s, px, n, vw, vh); break;
        case 15: fxConfetti(s, px, n, vw, vh); break;
        case 16: fxWaves(s, px, n, vw, vh); break;
        case 17: fxRipple(s, px, n, vw, vh); break;
        case 18: fxComet(s, px, n, vw, vh); break;
        case 19: fxBpm(s, px, n, vw, vh); break;
        default: fxSolid(s, px, n, vw, vh); break;
    }
}

RGB sunriseColor(uint16_t t, uint8_t& bri, uint8_t target) {
    RGB a{40, 0, 0};
    RGB b{190, 24, 0};
    RGB c{255, 96, 28};
    RGB d{255, 214, 170};
    if (t < 350) {
        bri = (uint8_t)((uint32_t)target * (40 + t / 4) / 1000);
        return lerpRgb(a, b, (uint16_t)(t * 255 / 350));
    }
    if (t < 700) {
        uint16_t u = (uint16_t)((t - 350) * 255 / 350);
        bri = (uint8_t)((uint32_t)target * (280 + (t - 350) / 2) / 1000);
        return lerpRgb(b, c, u);
    }
    uint16_t u = (uint16_t)((t - 700) * 255 / 300);
    if (u > 255) u = 255;
    bri = (uint8_t)((uint32_t)target * (650 + (t - 700) / 2) / 1000);
    if (bri > target) bri = target;
    return lerpRgb(c, d, u);
}

void scaleFrame(RGB* px, int n, uint8_t bri) {
    for (int i = 0; i < n; i++) px[i] = scaleRgb(px[i], bri);
}

}  // namespace

const char* effectKey(int index) {
    if (index < 0 || index >= FX_COUNT) return kKeys[0];
    return kKeys[index];
}

void effectsRender(const FxSnap& snap, RGB* pixels, int count) {
    if (count < 1) return;
    if (snap.hwGen != lastGen || snap.effect != lastFx) {
        memset(pixels, 0, (size_t)count * sizeof(RGB));
        memset(heat, 0, sizeof(heat));
        memset(shots, 0, sizeof(shots));
        memset(ripples, 0, sizeof(ripples));
        lastGen = snap.hwGen;
        lastFx = snap.effect;
        lastWall = millis();
    }
    int vw = 1;
    int vh = 1;
    visualSize(snap.map, vw, vh);
    if (vw < 1) vw = 1;
    if (vh < 1) vh = 1;

    if (snap.sunriseRun || snap.sunriseHold) {
        uint16_t t = 1000;
        if (snap.sunriseRun && snap.sunriseMin > 0) {
            uint32_t dur = (uint32_t)snap.sunriseMin * 60000UL;
            uint32_t el = millis() - snap.sunriseStartMs;
            if (el >= dur) {
                stateNoteSunriseDone();
                t = 1000;
            } else {
                t = (uint16_t)(el * 1000UL / dur);
            }
        }
        uint8_t bri = snap.sunriseTargetBri;
        RGB c = sunriseColor(t, bri, snap.sunriseTargetBri);
        fill(snap, pixels, count, vw, vh, scaleRgb(c, bri));
        return;
    }

    if (!snap.power) {
        memset(pixels, 0, (size_t)count * sizeof(RGB));
        return;
    }

    advance(snap.speed);
    if (!trail(snap.effect)) memset(pixels, 0, (size_t)count * sizeof(RGB));
    drawEffect(snap, pixels, count, vw, vh);

    uint8_t bri = snap.brightness;
    if (snap.nightRun && snap.nightMin > 0) {
        uint32_t dur = (uint32_t)snap.nightMin * 60000UL;
        uint32_t el = millis() - snap.nightStartMs;
        if (el >= dur) {
            stateNoteNightDone();
            memset(pixels, 0, (size_t)count * sizeof(RGB));
            return;
        }
        bri = (uint8_t)((uint32_t)snap.nightStartBri * (dur - el) / dur);
    }
    scaleFrame(pixels, count, bri);
}
