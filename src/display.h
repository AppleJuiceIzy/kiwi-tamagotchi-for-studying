#pragma once

#include <Arduino.h>
#include <time.h>

// GFX's built-in font is ASCII. Curly quotes and other UTF-8 from SSIDs and
// the server are mapped to ASCII before anything is printed.
void sanitizeForDisplay(char* dst, size_t n, const char* src);

// due is UTC. The phrase uses NTP local time in America/Edmonton.
void formatDeadline(char* dst, size_t n, time_t due);

void displayBegin();
void displayRender(uint32_t now);
void displayMessage(const char* title, const char* line);

// USB framebuffer mirror (KIWIFRM2): 'v' start, 'x' stop.
bool displayMirrorCommand(char c);
// On-device animation fps — used to throttle the stream if drawing lags.
void displayMirrorNoteFps(float fps);
