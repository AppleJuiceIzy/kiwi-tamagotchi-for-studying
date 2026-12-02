#include "button.h"

#include "config.h"

static bool wasDown = false;
static uint32_t downAt = 0;
static bool pairFired = false;
static bool resetFired = false;

void buttonBegin() { pinMode(PIN_BTN, INPUT_PULLUP); }

bool buttonDown() { return digitalRead(PIN_BTN) == LOW; }

uint32_t buttonHeldMs() {
  if (!buttonDown() || downAt == 0) return 0;
  return millis() - downAt;
}

bool buttonPairLatched() { return pairFired; }

ButtonEvent buttonPoll() {
  bool down = buttonDown();
  uint32_t now = millis();
  ButtonEvent ev = BTN_NONE;

  if (down && !wasDown) {
    downAt = now;
    pairFired = false;
    resetFired = false;
  }

  if (down && !resetFired) {
    uint32_t held = now - downAt;
    if (!pairFired && held >= LONG_PRESS_MS) {
      pairFired = true;
      ev = BTN_HOLD_PAIR;
    }
    if (held >= RESET_HOLD_MS) {
      resetFired = true;
      pairFired = true;
      ev = BTN_HOLD_RESET;
    }
  }

  if (!down && wasDown) {
    uint32_t held = now - downAt;
    // Releases shorter than 30 ms are switch bounce, same as the hardware test.
    if (!pairFired && !resetFired && held > 30) ev = BTN_SHORT;
  }

  wasDown = down;
  return ev;
}
