#pragma once

#include <stdint.h>

// ESP32-C3 Super Mini wiring. Do not renumber: the board is already built.
#define PIN_SCK   4    // OLED CLK
#define PIN_MOSI  6    // OLED DIN
#define PIN_CS    7    // OLED CS
#define PIN_DC    10   // OLED DC
#define PIN_RST   3    // OLED RST
#define PIN_BUZZ  5    // buzzer signal
#define PIN_BTN   1    // Kailh switch, other leg to GND

// 1 = blue 3-pin module (LOW = sounding).  0 = bare 2-pin piezo.
#define BUZZER_ACTIVE_LOW 1

// 0 = mute, 100 = loudest. Loudest is a 50% duty cycle, so the LEDC
// high-time is (50% * VOLUME/100). Active-low modules invert that.
#define VOLUME 10

#define SCREEN_W 128
#define SCREEN_H 128

#define C_BLACK 0x0000
#define C_WHITE 0xFFFF

inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b) {
  return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

#define FW_VERSION "0.1.0"

// No trailing slash. POST {API_BASE}/device-register  GET {API_BASE}/device-state
#define API_BASE "https://kiwigotchi.lovable.app/api/public"

#define WIFI_AP_NAME "Kiwi-Setup"

#define POLL_INTERVAL_MS 5000
#define POLL_BACKOFF_MS  30000

#define LONG_PRESS_MS 3000
#define RESET_HOLD_MS 10000
#define HOLD_HINT_MS  400

#define FRAME_MS 33  // ~30 fps

#define ANIM_FED_MS    2400
#define ANIM_REJECT_MS 1800
#define ANIM_DIED_MS   3600
#define ANIM_HATCH_MS  3400

// NVS namespace for the device token, pair code, and last event id.
#define NVS_NS "kiwi"
