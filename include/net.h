#pragma once

#include <stdint.h>

void netInit();
void netPoll();
bool netPortalOpen();
const char* netPhaseName();
const char* netHost();
void netIp(char* out, int cap);
int netScan(char* out, int cap);
void netNoteTz();
