#include "sound.h"

#include <Arduino.h>

#include "config.h"
#include "esp32-hal-ledc.h"

// Arduino-ESP32 2.0.x LEDC API (ledcAttach(pin, freq) is the 3.x form).
static const uint8_t LEDC_CH = 0;
static const uint8_t LEDC_BITS = 8;

struct ToneStep {
  uint16_t freq;  // 0 = rest (buzzer idle)
  uint16_t dur;
};

static const ToneStep CLICK[] = {{2600, 15}};
static const ToneStep BOOT[] = {{1300, 80}, {0, 30}, {1700, 80}, {0, 30}, {2200, 120}};
static const ToneStep PAIR[] = {{1800, 90}, {0, 40}, {2400, 140}};
static const ToneStep CHIRP[] = {{1500, 60}, {1900, 60}, {2400, 90}};
static const ToneStep HUNGRY[] = {{700, 120}, {0, 80}, {600, 160}};
static const ToneStep SICK[] = {{500, 250}};
static const ToneStep BUZZ[] = {{220, 180}, {0, 40}, {160, 280}, {0, 30}, {120, 220}};
static const ToneStep DEAD[] = {{880, 160}, {0, 40}, {784, 160}, {0, 40}, {659, 160}, {0, 40},
                                {523, 160}, {0, 40}, {392, 160}, {0, 40}, {262, 500}};

static const ToneStep* seq = nullptr;
static size_t seqLen = 0;
static size_t seqPos = 0;
static uint32_t stepUntil = 0;
static bool playing = false;
static bool ledcOn = false;

// Duty for the requested loudness. 100 maps to half the LEDC range.
static uint32_t buzzDuty() {
  uint32_t vol = VOLUME;
  if (vol > 100) vol = 100;
  const uint32_t maxDuty = (1u << LEDC_BITS) - 1;
  uint32_t duty = maxDuty * 50u * vol / 10000u;
  if (BUZZER_ACTIVE_LOW) duty = maxDuty - duty;
  return duty;
}

static void buzzIdle() {
  if (ledcOn) {
    ledcDetachPin(PIN_BUZZ);
    ledcOn = false;
  }
  pinMode(PIN_BUZZ, OUTPUT);
  digitalWrite(PIN_BUZZ, BUZZER_ACTIVE_LOW ? HIGH : LOW);
}

static void buzzNote(uint16_t freq) {
  if (VOLUME == 0 || freq == 0) {
    buzzIdle();
    return;
  }
  ledcSetup(LEDC_CH, freq, LEDC_BITS);
  if (!ledcOn) {
    ledcAttachPin(PIN_BUZZ, LEDC_CH);
    ledcOn = true;
  }
  ledcWrite(LEDC_CH, buzzDuty());
}

static void startSeq(const ToneStep* steps, size_t count) {
  seq = steps;
  seqLen = count;
  seqPos = 0;
  stepUntil = 0;
  playing = true;
}

void soundBegin() { buzzIdle(); }

void soundUpdate() {
  if (!playing) return;
  uint32_t now = millis();
  if (stepUntil != 0 && (int32_t)(now - stepUntil) < 0) return;

  if (seqPos >= seqLen) {
    buzzIdle();
    playing = false;
    return;
  }

  const ToneStep& step = seq[seqPos++];
  if (step.freq == 0) buzzIdle();
  else buzzNote(step.freq);
  stepUntil = now + step.dur;
}

void soundPlay(Cue cue) {
  switch (cue) {
    case CUE_CLICK: startSeq(CLICK, sizeof CLICK / sizeof CLICK[0]); break;
    case CUE_BOOT: startSeq(BOOT, sizeof BOOT / sizeof BOOT[0]); break;
    case CUE_PAIR: startSeq(PAIR, sizeof PAIR / sizeof PAIR[0]); break;
    case CUE_CHIRP: startSeq(CHIRP, sizeof CHIRP / sizeof CHIRP[0]); break;
    case CUE_HUNGRY: startSeq(HUNGRY, sizeof HUNGRY / sizeof HUNGRY[0]); break;
    case CUE_SICK: startSeq(SICK, sizeof SICK / sizeof SICK[0]); break;
    case CUE_BUZZ: startSeq(BUZZ, sizeof BUZZ / sizeof BUZZ[0]); break;
    case CUE_DEAD: startSeq(DEAD, sizeof DEAD / sizeof DEAD[0]); break;
    default: break;
  }
}
