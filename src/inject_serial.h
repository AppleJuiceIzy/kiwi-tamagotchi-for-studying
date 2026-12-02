#pragma once

// Force-included into project sources (not serial_gate.cpp) so every
// Serial.* log goes through GatedSerial and can be muted while mirroring.
#include <Arduino.h>
#include "serial_gate.h"

#define Serial GatedSerial
