#pragma once

#include <stdint.h>

void buttonInit();
void buttonPoll();
bool buttonHeld();
uint32_t buttonHeldMs();
