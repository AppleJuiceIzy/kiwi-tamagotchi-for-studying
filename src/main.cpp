#include <Arduino.h>

#include "button.h"
#include "config.h"
#include "display.h"
#include "net.h"
#include "scene.h"
#include "serial_gate.h"
#include "sound.h"
#include "state.h"

static void dispatch(ButtonEvent ev) {
  if (ev == BTN_HOLD_RESET) {
    displayMessage("RESET", "erasing Wi-Fi");
    netFactoryReset();
    return;
  }
  if (ev == BTN_HOLD_PAIR) stateShowPairing();

  NetPhase phase = netPhase();
  bool setup = phase != NET_READY || !stateIsPaired();
  if (ev == BTN_SHORT) {
    if (setup) Serial.println("[btn] short press ignored");
    else {
      PetView before = stateView();
      stateShortPress();
      PetView after = stateView();
      if (before.screen == SCR_PET || after.screen == SCR_PET) sceneGreet();
    }
  }

  Cue cue = stateTakeCue();
  if (cue != CUE_NONE) soundPlay(cue);
  else if (ev == BTN_SHORT) soundPlay(CUE_CLICK);
  else if (ev == BTN_HOLD_PAIR) soundPlay(CUE_PAIR);
}

void setup() {
  // 16 KB TX ring before begin — mirror frames write through it without a
  // giant buffer, and setTxTimeoutMs(100) caps how long a stalled host can block.
  Serial.setTxBufferSize(16384);
  Serial.begin(115200);
  Serial.setTxTimeoutMs(100);
  // Single core: keep the frame loop ahead of the HTTPS task so a poll
  // cannot stretch the 33 ms frame. The net task still runs inside delay().
  vTaskPrioritySet(nullptr, 2);
  // Pixels before any Wi-Fi call. The radio start waits until loop()
  // has pushed this frame, so a slow join cannot leave the panel blank.
  displayBegin();
  soundBegin();
  buttonBegin();
  stateBegin();
  netPrepare();
  soundPlay(CUE_BOOT);
  Serial.printf("\n=== KIWI %s ===\n", FW_VERSION);
  kiwiCrcSelfTest();
}

void loop() {
  static uint32_t lastFrame = 0;
  static bool radioStarted = false;

  uint32_t now = millis();
  if (radioStarted) netLoop();

  dispatch(buttonPoll());
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (!displayMirrorCommand(c)) sceneCommand(c);
  }
  soundUpdate();
  stateTick();

  if (now - lastFrame >= FRAME_MS) {
    static uint32_t frames = 0, fpsT = 0;
    lastFrame = now;
    frames++;
    if (fpsT == 0) fpsT = now;
    if (now - fpsT >= 1000) {
      float fps = frames * 1000.f / (float)(now - fpsT);
      displayMirrorNoteFps(fps);
      Serial.printf("[fps] %.1f\n", fps);
      if (fps < 25.f) Serial.printf("[fps] below 25 (%.1f)\n", fps);
      frames = 0;
      fpsT = now;
    }
    displayRender(now);
    if (!radioStarted) {
      radioStarted = true;
      netStartRadio();
    }
  }
  delay(1);  // yield so the network task and the idle task run on the single core
}
