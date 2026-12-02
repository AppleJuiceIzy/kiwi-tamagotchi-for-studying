#pragma once

#include <Arduino.h>
#include <time.h>

enum Mood : uint8_t { MOOD_HAPPY, MOOD_HUNGRY, MOOD_SICK, MOOD_DEAD };
enum Screen : uint8_t { SCR_PET, SCR_TODAY, SCR_NEXT, SCR_SYSTEM, SCR_COUNT };
enum Anim : uint8_t { ANIM_NONE, ANIM_FED, ANIM_REJECTED, ANIM_DIED, ANIM_HATCHED };

enum Cue : uint8_t {
  CUE_NONE,
  CUE_CLICK,
  CUE_BOOT,
  CUE_PAIR,
  CUE_CHIRP,
  CUE_BUZZ,
  CUE_DEAD,
  CUE_HUNGRY,
  CUE_SICK
};

// Server snapshot. Health shown on screen is this sample minus decay_per_sec
// for the time since sampledAt — the only health math that runs on the device.
struct PetSnapshot {
  bool haveServer;
  bool linkKnown;
  bool paired;
  char pairCode[12];
  char petName[32];
  Mood mood;
  float health;
  float decayPerSec;
  uint32_t sampledAt;
  int minutesToday;
  int goalMinutes;
  int daySecondsLeft;
  int streak;
  bool crunch;
  bool nextPresent;
  char nextTitle[64];
  char nextKind[24];
  time_t nextDue;
  char kiwiLine[96];
  uint32_t lastSyncAt;
};

struct PetView {
  PetSnapshot s;
  bool online;
  char notice[80];
  float healthShown;
  int daySecondsShown;
  Screen screen;
  bool showPairing;
  Anim anim;
  uint32_t animStarted;
};

void stateBegin();
PetView stateView();

// Publish a full server snapshot. eventType is non-null only when last_event.id changed.
void statePublish(const PetSnapshot& next, const char* eventType);

void stateSetOnline(bool online);
void stateSetNotice(const char* msg);
bool stateIsPaired();
void stateShortPress();
void stateShowPairing();
Cue stateTakeCue();
void stateTick();

const char* stateMoodName(Mood mood);
const char* stateScreenName(Screen screen);
