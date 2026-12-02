#include "state.h"

#include <cstring>

#include "config.h"
#include "freertos/semphr.h"

static SemaphoreHandle_t mu = nullptr;
static PetSnapshot published;
static bool online = false;
static Screen screen = SCR_PET;
static bool userPairing = false;
static char notice[80];
static Anim anim = ANIM_NONE;
static uint32_t animStarted = 0;
static Cue pendingCue = CUE_NONE;
static bool snapLive = false;

const char* stateMoodName(Mood mood) {
  switch (mood) {
    case MOOD_HUNGRY: return "hungry";
    case MOOD_SICK: return "sick";
    case MOOD_DEAD: return "dead";
    default: return "happy";
  }
}

const char* stateScreenName(Screen s) {
  switch (s) {
    case SCR_TODAY: return "today";
    case SCR_NEXT: return "next";
    case SCR_SYSTEM: return "system";
    default: return "pet";
  }
}

static const char* animName(Anim a) {
  switch (a) {
    case ANIM_FED: return "fed";
    case ANIM_REJECTED: return "rejected";
    case ANIM_DIED: return "died";
    case ANIM_HATCHED: return "hatched";
    default: return "none";
  }
}

static uint32_t animMs(Anim a) {
  switch (a) {
    case ANIM_FED: return ANIM_FED_MS;
    case ANIM_REJECTED: return ANIM_REJECT_MS;
    case ANIM_DIED: return ANIM_DIED_MS;
    case ANIM_HATCHED: return ANIM_HATCH_MS;
    default: return 0;
  }
}

void stateBegin() {
  mu = xSemaphoreCreateMutex();
  memset(&published, 0, sizeof published);
  published.mood = MOOD_HAPPY;
  notice[0] = 0;
}

static void lock() { xSemaphoreTake(mu, portMAX_DELAY); }
static void unlock() { xSemaphoreGive(mu); }

PetView stateView() {
  PetView v;
  lock();
  v.s = published;
  v.online = online;
  memcpy(v.notice, notice, sizeof v.notice);
  v.screen = screen;
  v.anim = anim;
  v.animStarted = animStarted;
  v.showPairing = userPairing && published.paired && anim == ANIM_NONE;

  float h = published.health;
  if (published.haveServer && published.decayPerSec > 0.f && published.mood != MOOD_DEAD &&
      published.sampledAt != 0) {
    float sec = (millis() - published.sampledAt) / 1000.f;
    if (sec < 0.f) sec = 0.f;
    if (sec > 120.f) sec = 120.f;
    h -= published.decayPerSec * sec;
  }
  if (h < 0.f) h = 0.f;
  if (h > 100.f) h = 100.f;
  v.healthShown = h;

  int left = 0;
  if (published.haveServer && published.sampledAt != 0) {
    left = published.daySecondsLeft - (int)((millis() - published.sampledAt) / 1000);
    if (left < 0) left = 0;
  }
  v.daySecondsShown = left;
  unlock();
  return v;
}

static bool sameText(const char* a, const char* b) { return strcmp(a, b) == 0; }

void statePublish(const PetSnapshot& incoming, const char* eventType) {
  PetSnapshot next = incoming;
  if (next.health < 0.f) next.health = 0.f;
  if (next.health > 100.f) next.health = 100.f;
  if (next.decayPerSec < 0.f) next.decayPerSec = 0.f;
  if (next.minutesToday < 0) next.minutesToday = 0;
  if (next.goalMinutes < 0) next.goalMinutes = 0;

  PetSnapshot old;
  bool wasLive = false;
  bool started = false;
  bool unknown = false;
  Anim startedAnim = ANIM_NONE;
  bool pairedRise = false;

  lock();
  old = published;
  wasLive = snapLive;
  published = next;

  Cue cue = CUE_NONE;
  if (wasLive && next.haveServer && next.mood != old.mood) {
    if (next.mood == MOOD_HUNGRY) cue = CUE_HUNGRY;
    else if (next.mood == MOOD_SICK) cue = CUE_SICK;
  }

  if (eventType && eventType[0]) {
    if (strcasecmp(eventType, "fed") == 0) {
      startedAnim = ANIM_FED;
      cue = CUE_CHIRP;
    } else if (strcasecmp(eventType, "rejected") == 0) {
      startedAnim = ANIM_REJECTED;
      cue = CUE_BUZZ;
    } else if (strcasecmp(eventType, "died") == 0) {
      startedAnim = ANIM_DIED;
      cue = CUE_DEAD;
    } else if (strcasecmp(eventType, "hatched") == 0) {
      startedAnim = ANIM_HATCHED;
      cue = CUE_BOOT;
    } else {
      unknown = true;
    }
    if (startedAnim != ANIM_NONE) {
      anim = startedAnim;
      animStarted = millis();
      screen = SCR_PET;
      userPairing = false;
      started = true;
    }
  }

  if (!old.paired && next.paired) {
    userPairing = false;
    pairedRise = true;
  }
  if (cue != CUE_NONE) pendingCue = cue;
  if (next.haveServer) snapLive = true;
  unlock();

  if (!old.haveServer && next.haveServer) {
    Serial.printf(
        "[state] sync mood=%s hp=%.0f decay=%.4f min=%d/%d streak=%d crunch=%d day=%ds paired=%d code=%s\n",
        stateMoodName(next.mood), next.health, next.decayPerSec, next.minutesToday, next.goalMinutes,
        next.streak, next.crunch ? 1 : 0, next.daySecondsLeft, next.paired ? 1 : 0, next.pairCode);
    Serial.printf("[state] line \"%s\"\n", next.kiwiLine);
    if (next.nextPresent) {
      Serial.printf("[state] deadline \"%s\" %s due=%ld\n", next.nextTitle, next.nextKind,
                    (long)next.nextDue);
    }
  } else {
    if (next.mood != old.mood) {
      Serial.printf("[state] mood %s -> %s\n", stateMoodName(old.mood), stateMoodName(next.mood));
    }
    if (next.haveServer && (int)next.health != (int)old.health) {
      Serial.printf("[state] health %.0f\n", next.health);
    }
    if (next.decayPerSec != old.decayPerSec && next.haveServer) {
      Serial.printf("[state] decay %.4f/s\n", next.decayPerSec);
    }
    if (next.minutesToday != old.minutesToday || next.goalMinutes != old.goalMinutes) {
      Serial.printf("[state] minutes %d/%d\n", next.minutesToday, next.goalMinutes);
    }
    if (next.streak != old.streak) Serial.printf("[state] streak %d\n", next.streak);
    if (next.crunch != old.crunch) Serial.printf("[state] crunch %s\n", next.crunch ? "on" : "off");
    if (next.daySecondsLeft != old.daySecondsLeft) {
      Serial.printf("[state] day ends in %ds\n", next.daySecondsLeft);
    }
    if (next.paired != old.paired || !sameText(next.pairCode, old.pairCode)) {
      Serial.printf("[state] paired %s code=%s\n", next.paired ? "yes" : "no", next.pairCode);
    }
    if (!sameText(next.kiwiLine, old.kiwiLine)) {
      Serial.printf("[state] line \"%s\"\n", next.kiwiLine);
    }
    if (next.nextPresent != old.nextPresent || next.nextDue != old.nextDue ||
        !sameText(next.nextTitle, old.nextTitle) || !sameText(next.nextKind, old.nextKind)) {
      if (next.nextPresent) {
        Serial.printf("[state] deadline \"%s\" %s due=%ld\n", next.nextTitle, next.nextKind,
                      (long)next.nextDue);
      } else {
        Serial.println("[state] deadline cleared");
      }
    }
  }

  if (started) Serial.printf("[anim] %s\n", animName(startedAnim));
  if (unknown) Serial.printf("[anim] unknown event \"%s\"\n", eventType);
  if (pairedRise && (old.haveServer || old.linkKnown)) {
    Serial.println("[state] paired, showing pet");
  }
}

void stateSetOnline(bool on) {
  bool changed = false;
  lock();
  if (online != on) {
    online = on;
    changed = true;
  }
  unlock();
  if (changed) Serial.printf("[state] %s\n", on ? "online" : "offline");
}

void stateSetNotice(const char* msg) {
  if (!msg) msg = "";
  bool changed = false;
  lock();
  if (strcmp(notice, msg) != 0) {
    strlcpy(notice, msg, sizeof notice);
    changed = true;
  }
  unlock();
  if (!changed) return;
  if (msg[0]) Serial.printf("[state] %s\n", msg);
  else Serial.println("[state] notice cleared");
}

bool stateIsPaired() {
  lock();
  bool paired = published.paired;
  unlock();
  return paired;
}

void stateShortPress() {
  Screen next = SCR_PET;
  bool leavePair = false;
  bool ignored = false;
  lock();
  if (!published.paired) {
    ignored = true;
  } else if (userPairing) {
    userPairing = false;
    screen = SCR_PET;
    leavePair = true;
    next = SCR_PET;
  } else {
    screen = (Screen)((screen + 1) % SCR_COUNT);
    next = screen;
  }
  unlock();
  if (ignored) Serial.println("[btn] short press ignored, not paired");
  else if (leavePair) Serial.println("[btn] short press -> pet");
  else Serial.printf("[btn] short press -> %s\n", stateScreenName(next));
}

void stateShowPairing() {
  lock();
  userPairing = true;
  unlock();
  Serial.println("[btn] hold -> pairing");
}

Cue stateTakeCue() {
  lock();
  Cue c = pendingCue;
  pendingCue = CUE_NONE;
  unlock();
  return c;
}

void stateTick() {
  Anim done = ANIM_NONE;
  lock();
  if (anim != ANIM_NONE && millis() - animStarted >= animMs(anim)) {
    done = anim;
    anim = ANIM_NONE;
  }
  unlock();
  if (done != ANIM_NONE) Serial.printf("[anim] %s done\n", animName(done));
}
