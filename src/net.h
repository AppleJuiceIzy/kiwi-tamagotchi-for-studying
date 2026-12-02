#pragma once

#include <Arduino.h>

enum NetPhase : uint8_t {
  NET_BOOT,       // splash is up, radio not started
  NET_PORTAL,     // captive portal Kiwi-Setup
  NET_WIFI,       // joining a saved network
  NET_REGISTER,   // POST device-register
  NET_READY       // token saved; pair screen or live pet
};

// NVS only. Does not touch Wi-Fi.
void netPrepare();
// Call once, after the boot splash is already on the panel.
void netStartRadio();
void netLoop();
void netFactoryReset();

NetPhase netPhase();
bool netWifiUp();
bool netPortalUp();
bool netHasJoined();

// Suppress WiFiManager Serial chatter while the framebuffer mirror is on.
void netSetSerialQuiet(bool quiet);
