#pragma once

#include "state.h"

void ledsInit();
void ledsPoll(const FxSnap& snap, bool draw);
void ledsSetOta(bool active);
void ledsHoldPreview(bool held, uint32_t heldMs);
