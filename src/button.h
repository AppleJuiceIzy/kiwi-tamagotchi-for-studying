#pragma once

#include <Arduino.h>

enum ButtonEvent : uint8_t { BTN_NONE, BTN_SHORT, BTN_HOLD_PAIR, BTN_HOLD_RESET };

void buttonBegin();
ButtonEvent buttonPoll();
bool buttonDown();
uint32_t buttonHeldMs();
bool buttonPairLatched();
