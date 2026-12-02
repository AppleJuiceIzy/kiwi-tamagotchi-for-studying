#include "scene.h"

#include <cmath>
#include <cstring>
#include <time.h>

#include "config.h"
#include "net.h"
#include "sound.h"
#include "world_bg.h"

#if __has_include("kiwi_sprites.h")
#include "kiwi_sprites.h"
#else
#define KIWI_HAS_SPRITES 0
#endif

// The world image is indexed. Colour lives only in the active palette, so a
// time-of-day change is a fade of 36 entries plus a cache rebuild, never a redraw.

enum Act : uint8_t {
  ACT_IDLE, ACT_WALK, ACT_HOP, ACT_HOPS, ACT_LOOK, ACT_FORAGE, ACT_EAT, ACT_DRINK,
  ACT_READ, ACT_SPIN, ACT_NAP, ACT_SIT, ACT_WAVE, ACT_DIG, ACT_FED, ACT_REJECT,
  ACT_DIE, ACT_HATCH, ACT_BURROW, ACT_OFFSCREEN
};

enum Phase : uint8_t { PH_GOTO, PH_ACT, PH_EVENT, PH_FADE, PH_DEAD };
enum Dir : uint8_t { DIR_L, DIR_R, DIR_U, DIR_D };
enum Tod : int { TOD_DAY = 0, TOD_GOLD = 1, TOD_NIGHT = 2, TOD_AUTO = 3 };

static const char* ACT_NAME[] = {
    "idle", "walk", "hop", "hops", "look", "forage", "eat", "drink",
    "read", "spin", "nap", "sit", "wave", "dig", "fed", "reject", "death", "hatch",
    "burrow", "offscreen"};

static const uint16_t* PAL_OF[] = {WORLD_PAL_DAY, WORLD_PAL_GOLDEN, WORLD_PAL_NIGHT};

static uint16_t active[WORLD_COLORS];
static uint16_t fadeFrom[WORLD_COLORS];
static uint16_t fadeTo[WORLD_COLORS];
static uint16_t bg[WORLD_W * WORLD_H];
static bool cacheDirty = true;
static bool fading = false;
static float fadeT = 0.f;
static float fadeDur = 2.f;
static int fadeStep = -1;
static int fadeKind = 0;  // 0 tod, 1 into dead, 2 out of dead
static int shownTod = TOD_DAY;
static bool deadWorld = false;
static bool ntpArmed = false;

static uint32_t starFlipAt = 0;
static bool starDim = false;
static uint32_t waterFlipAt = 0;
static bool waterHi = false;
static bool shooting = false;
static float shootT = 0.f;
static float nextShoot = 25.f;
static int shootX = 0, shootY = 12;

struct Brain {
  float x, y, tx, ty;
  Dir dir;
  Phase phase;
  Act act;
  float t, dur;
  int hops;
  uint8_t sub;
  int8_t side;
  int moodLock;
  int todLock;
  bool deadLatched;
  bool greet;
  bool fallReady;
  bool exitHold;
  bool scripted;
  uint8_t rout;
  uint8_t lastRout;
  Act lastAct;
  uint8_t step;
  uint8_t nstep;
  Act queue[6];
  int8_t qspot[6];
  uint8_t trans;  // 1 sit down, 2 stand up
  Act seat;
  uint8_t bph;  // 1 approach, 2 enter, 3 hidden, 4 exit, 5 walk clear
  bool fastExit;
  bool pendingOn;
  bool pendingScript;
  Act pendingAct;
  bool hasVia;
  float viaX, viaY;
  float markX, markY;
  float stillFor, walkedFor;
  uint8_t sitPose;
  uint8_t lastSitPose;
  uint32_t hopReadyAt;
  uint32_t seenEvent;
  uint32_t rng;
};

static Brain br;

static int rndi(int n) {
  br.rng = br.rng * 1664525u + 1013904223u;
  if (n <= 1) return 0;
  return (int)((br.rng >> 16) % (uint32_t)n);
}
static float rndf(float a, float b) { return a + (rndi(1000) / 1000.f) * (b - a); }

static uint16_t lerp565(uint16_t a, uint16_t b, int t) {
  int ar = (a >> 11) & 31, ag = (a >> 5) & 63, ab = a & 31;
  int brc = (b >> 11) & 31, bg = (b >> 5) & 63, bb = b & 31;
  int r = ar + ((brc - ar) * t >> 8);
  int g = ag + ((bg - ag) * t >> 8);
  int bl = ab + ((bb - ab) * t >> 8);
  return (uint16_t)((r << 11) | (g << 5) | bl);
}

static uint16_t desat(uint16_t c, int t) {
  int r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
  int y = (r * 2 + g / 2 + b) / 4;
  y = y * 3 / 4;
  r = r + ((y - r) * t >> 8);
  g = g + (((y * 2) - g) * t >> 8);
  b = b + ((y - b) * t >> 8);
  if (r < 0) r = 0;
  if (g < 0) g = 0;
  if (b < 0) b = 0;
  return (uint16_t)((r << 11) | (g << 5) | b);
}

// Burrow mouth from the world art (centre 24, inner arch). While the kiwi is
// stepping through it, pixels outside the opening are dropped so it sinks in.
static int holeClip = 0;

static void putPx(uint16_t* dst, int x, int y, uint16_t c) {
  if ((unsigned)x >= 128 || (unsigned)y >= 128) return;
  if (holeClip) {
    bool inMouth = x >= 14 && x <= 34 && y >= 84 && y <= 96;
    bool inFront = y >= 97;
    if (!inMouth && !inFront) return;
  }
  // Canvas rotation is 90 degrees clockwise, same as every other screen.
  dst[(127 - y) + x * 128] = c;
}

static int clockTod() {
  time_t now = time(nullptr);
  if (now < 1700000000) return TOD_DAY;
  struct tm local;
  localtime_r(&now, &local);
  int mins = local.tm_hour * 60 + local.tm_min;
  if (mins >= 17 * 60 + 30 || mins < 7 * 60) return TOD_NIGHT;
  if (mins < 9 * 60 || mins >= 15 * 60 + 30) return TOD_GOLD;
  return TOD_DAY;
}

static int wantedTod() {
  if (br.todLock != TOD_AUTO) return br.todLock;
  return clockTod();
}

static void copyPal(uint16_t* dst, const uint16_t* src) {
  memcpy(dst, src, sizeof(uint16_t) * WORLD_COLORS);
}

static void applyStarWater() {
  int tod = deadWorld ? -1 : wantedTod();
  if (!deadWorld && tod == TOD_NIGHT) {
    uint16_t brightT = WORLD_PAL_NIGHT[W_STAR_T];
    uint16_t brightM = WORLD_PAL_NIGHT[W_STAR_M];
    uint16_t dimT = lerp565(brightT, WORLD_PAL_NIGHT[W_SKY0], 180);
    uint16_t dimM = lerp565(brightM, WORLD_PAL_NIGHT[W_SKY1], 180);
    active[W_STAR_T] = starDim ? dimT : brightT;
    active[W_STAR_M] = starDim ? dimM : brightM;
  }
  if (!deadWorld && waterHi) {
    uint16_t a = active[W_WATER];
    active[W_WATER] = active[W_WATER_HI];
    active[W_WATER_HI] = a;
  }
}

static void rebuildCache() {
  for (int i = 0; i < WORLD_W * WORLD_H; i++) {
    uint8_t idx = pgm_read_byte(&WORLD_PIXELS[i]);
    bg[i] = active[idx];
  }
  cacheDirty = false;
}

static void startFade(const uint16_t* target, float seconds, int kind) {
  copyPal(fadeFrom, active);
  copyPal(fadeTo, target);
  fadeT = 0.f;
  fadeStep = -1;
  fadeDur = seconds;
  fadeKind = kind;
  fading = true;
}

static void snapPal(const uint16_t* target, bool dead) {
  copyPal(active, target);
  fading = false;
  deadWorld = dead;
  applyStarWater();
  cacheDirty = true;
}

static void armNtp() {
  if (ntpArmed || !netWifiUp()) return;
  configTzTime("MST7MDT,M3.2.0,M11.1.0", "pool.ntp.org", "time.nist.gov");
  ntpArmed = true;
  Serial.println("[time] NTP America/Edmonton");
}

#if KIWI_HAS_SPRITES
static int gifAt(uint8_t clip, float t, bool loop, bool reverse) {
  int a = pgm_read_byte(&KIWI_CLIP_FIRST[clip]);
  int b = pgm_read_byte(&KIWI_CLIP_LAST[clip]);
  int n = b - a + 1;
  int i = (int)(t * 1000.f / 90.f);
  if (i < 0) i = 0;
  if (reverse) {
    if (i >= n) i = n - 1;
    i = n - 1 - i;
  } else if (loop) {
    i %= n;
  } else if (i >= n) {
    i = n - 1;
  }
  return a + i;
}

static uint8_t kiwiPix(int unique, int x, int y, bool mirror, bool flipV) {
  if (mirror) x = KIWI_BOX_W - 1 - x;
  if (flipV) y = KIWI_BOX_H - 1 - y;
  if ((unsigned)x >= KIWI_BOX_W || (unsigned)y >= KIWI_BOX_H) return 0;
  int i = y * KIWI_BOX_W + x;
  uint8_t byte = pgm_read_byte(&KIWI_FRAMES[unique][i >> 1]);
  return (i & 1) ? (byte & 0x0f) : (byte >> 4);
}

static void blitKiwi(uint16_t* dst, uint8_t clip, float t, int feetX, int feetY, bool mirror,
                    bool flipV, bool loop, bool sick, bool reverse) {
  int gif = gifAt(clip, t, loop, reverse);
  int unique = pgm_read_byte(&KIWI_GIF_MAP[gif]);
  int ax = pgm_read_byte(&KIWI_CLIP_AX[clip]);
  int ay = pgm_read_byte(&KIWI_CLIP_AY[clip]);
  if (mirror) ax = KIWI_BOX_W - 1 - ax;
  int left, top;
  if (!flipV) {
    left = feetX - ax;
    top = feetY - ay;
  } else {
    int topOpaque = 0;
    for (int y = 0; y < KIWI_BOX_H; y++) {
      bool any = false;
      for (int x = 0; x < KIWI_BOX_W; x++)
        if (kiwiPix(unique, x, y, mirror, false)) {
          any = true;
          break;
        }
      if (any) {
        topOpaque = y;
        break;
      }
    }
    left = feetX - KIWI_BOX_W / 2;
    top = feetY - (KIWI_BOX_H - 1 - topOpaque);
  }
  for (int y = 0; y < KIWI_BOX_H; y++) {
    for (int x = 0; x < KIWI_BOX_W; x++) {
      uint8_t i = kiwiPix(unique, x, y, mirror, flipV);
      if (!i) continue;
      uint16_t c = pgm_read_word(&KIWI_PAL[i]);
      if (sick) {
        int r = ((c >> 11) & 31) * 3 / 4;
        int g = ((c >> 5) & 63) + 12;
        if (g > 63) g = 63;
        c = (uint16_t)((r << 11) | (g << 5) | (c & 31));
      }
      if (deadWorld && !fading) c = desat(c, 256);
      putPx(dst, left + x, top + y, c);
    }
  }
}
#else
static void blitPlaceholder(uint16_t* dst, int feetX, int feetY, bool faceR, int dy) {
  uint16_t body = 0xa326, beak = 0xd2ac, ink = 0x18c3;
  for (int y = -14; y <= -4; y++)
    for (int x = -8; x <= 8; x++)
      if (x * x / 2 + (y + 9) * (y + 9) < 28) putPx(dst, feetX + x, feetY + y + dy, body);
  int dir = faceR ? 1 : -1;
  for (int i = 0; i < 8; i++) putPx(dst, feetX + dir * (6 + i), feetY - 10 + dy, beak);
  putPx(dst, feetX + dir * 3, feetY - 12 + dy, ink);
}
#endif

static int idleClip(Dir d) {
#if KIWI_HAS_SPRITES
  if (d == DIR_L) return CLIP_IDLE_LEFT;
  if (d == DIR_R) return CLIP_IDLE_RIGHT;
  if (d == DIR_U) return CLIP_IDLE_BACK;
  return CLIP_IDLE_FRONT;
#else
  (void)d;
  return 0;
#endif
}

static int walkClip(Dir d) {
#if KIWI_HAS_SPRITES
  if (d == DIR_L) return CLIP_WALK_LEFT;
  if (d == DIR_R) return CLIP_WALK_RIGHT;
  if (d == DIR_U) return CLIP_WALK_AWAY;
  return CLIP_WALK_TOWARD;
#else
  (void)d;
  return 0;
#endif
}

static void faceTarget() {
  float dx = br.tx - br.x, dy = br.ty - br.y;
  if (fabsf(dx) >= fabsf(dy)) br.dir = dx < 0 ? DIR_L : DIR_R;
  else br.dir = dy < 0 ? DIR_U : DIR_D;
}

static float clampFeet(float y) {
  if (y < WORLD_GROUND_Y_MIN) return WORLD_GROUND_Y_MIN;
  if (y > WORLD_GROUND_Y_MAX) return WORLD_GROUND_Y_MAX;
  return y;
}

// Feet X for on-screen walks. Ground-band clamp is Y-only; this is separate.
#if KIWI_HAS_SPRITES
static const float KIWI_SPRITE_W = (float)KIWI_BOX_W;
#else
static const float KIWI_SPRITE_W = 24.f;
#endif

static float clampWalkX(float x) {
  const float lo = 4.f;
  const float hi = 124.f - 24.f;  // ~visible body width, keeps props reachable
  if (x < lo) return lo;
  if (x > hi) return hi;
  return x;
}

static bool kiwiFullyOffscreen() {
  // br.x is feet; treat the sprite box as centered on feet.
  float left = br.x - KIWI_SPRITE_W * 0.5f;
  return (left + KIWI_SPRITE_W < 0.f) || (left > 127.f);
}

static float offscreenExitX(int side) {
  // Spec is left-edge coords (-W-6 / 128+6); convert to feet (box center).
  float leftEdge = side < 0 ? (-KIWI_SPRITE_W - 6.f) : (128.f + 6.f);
  return leftEdge + KIWI_SPRITE_W * 0.5f;
}

static int spotX(int sp) {
  switch (sp) {
    case 0: return WORLD_BURROW_X;
    case 1: return WORLD_BOOKS_X;
    case 2: return WORLD_SIGN_X;
    case 3: return WORLD_BOWL_X;
    case 4: return WORLD_DISH_X;
    default: return 68;
  }
}
static int spotY(int sp) {
  switch (sp) {
    case 0: return WORLD_BURROW_Y;
    case 1: return WORLD_BOOKS_Y;
    case 2: return WORLD_SIGN_Y;
    case 3: return WORLD_BOWL_Y;
    case 4: return WORLD_DISH_Y;
    default: return 112;
  }
}

static int spotFor(Act a, Mood mood) {
  switch (a) {
    case ACT_HATCH:
    case ACT_DIE:
    case ACT_BURROW: return 0;
    case ACT_NAP: return 5;
    case ACT_DIG: return 1;
    case ACT_READ: return 1;
    case ACT_SIT:
    case ACT_LOOK: return 2;
    case ACT_EAT:
    case ACT_FED: return 3;
    case ACT_DRINK: return 4;
    case ACT_FORAGE: return mood == MOOD_HUNGRY ? 3 : 5;
    case ACT_WALK: return 1 + rndi(5);
    default: return -1;
  }
}

enum Rout : uint8_t {
  ROUT_NONE, ROUT_GAP, ROUT_MEAL, ROUT_READ, ROUT_BURROW, ROUT_WANDER,
  ROUT_OFF, ROUT_NAP, ROUT_WATCH, ROUT_DRINK, ROUT_DIG
};

static const char* ROUT_NAME[] = {
    "none", "gap", "meal", "read", "burrow", "wander", "offscreen", "nap", "watch", "drink", "dig"};

static bool seated(Act a) { return a == ACT_SIT || a == ACT_NAP || a == ACT_READ; }

enum SitPose : uint8_t { POSE_BACK = 1, POSE_SIDE = 2, POSE_FRONT = 3 };
// Single frames, checked against the contact sheet. GIF 121 is the same
// curled back sprite as 116, so the side pose is GIF 124.
static const float SIT_TT_BACK = 2.f * 0.09f;   // gif 116
static const float SIT_TT_SIDE = 0.f;           // gif 124
static const float SIT_TT_FRONT = 3.f * 0.09f;  // gif 127

static void pickSitPose(Act a) {
  bool near = fabsf(br.x - (float)WORLD_BURROW_X) <= 24.f;
  if (a == ACT_READ || a == ACT_SIT) {
    br.sitPose = POSE_FRONT;
  } else if (near || br.lastSitPose == POSE_BACK) {
    br.sitPose = POSE_SIDE;
  } else if (br.lastSitPose == POSE_SIDE) {
    br.sitPose = POSE_BACK;
  } else {
    br.sitPose = rndi(2) ? POSE_BACK : POSE_SIDE;
  }
  if (near && br.sitPose == POSE_BACK) br.sitPose = POSE_SIDE;
  br.lastSitPose = br.sitPose;
}

static float standHop(float t) {
  if (t < 0.08f) return 1.f;
  if (t < 0.18f) return 1.f - (t - 0.08f) / 0.10f * 4.f;
  if (t < 0.32f) return -3.f * (1.f - (t - 0.18f) / 0.14f);
  return 0.f;
}

static float rollDur(Act a, bool gap) {
  if (gap && a == ACT_IDLE) return rndf(1.5f, 3.f);
  switch (a) {
    case ACT_SIT:
    case ACT_NAP:
    case ACT_READ: return rndf(6.f, 15.f);
    case ACT_IDLE: return rndf(3.f, 6.f);
    case ACT_FORAGE:
    case ACT_EAT:
    case ACT_DRINK:
    case ACT_DIG: return rndf(3.f, 6.f);
    case ACT_LOOK: return rndf(2.f, 4.f);
    case ACT_HOP:
    case ACT_HOPS: return 0.35f;
    case ACT_SPIN: return 0.96f;
    case ACT_WAVE: return 0.9f;
    default: return 0.9f;
  }
}

static float loopLen(Act a) {
  switch (a) {
    case ACT_WALK: return 12 * 0.09f;
    case ACT_IDLE:
    case ACT_LOOK: return 8 * 0.09f;
    case ACT_FORAGE:
    case ACT_EAT:
    case ACT_DRINK:
    case ACT_DIG:
    case ACT_SIT:
    case ACT_READ:
    case ACT_NAP: return 0.f;
    case ACT_SPIN: return 0.32f;
    default: return 0.f;
  }
}

static bool atLoopEnd(float t, float dt, float len) {
  if (len <= 0.02f) return true;
  float prev = t - dt;
  if (prev < 0.f) return false;
  return (int)(t / len) > (int)(prev / len);
}

static void pushStep(Act a, int spot) {
  if (br.nstep >= 6) return;
  br.queue[br.nstep] = a;
  br.qspot[br.nstep] = (int8_t)spot;
  br.nstep++;
}

static void fillRout(Rout r) {
  br.nstep = 0;
  br.step = 0;
  switch (r) {
    case ROUT_GAP: pushStep(ACT_IDLE, -1); break;
    case ROUT_MEAL:
      pushStep(ACT_WALK, 3);
      pushStep(ACT_EAT, 3);
      pushStep(ACT_LOOK, 3);
      pushStep(ACT_WALK, 5);
      pushStep(ACT_IDLE, -1);
      break;
    case ROUT_READ:
      pushStep(ACT_WALK, 1);
      pushStep(ACT_READ, 1);
      pushStep(ACT_LOOK, 1);
      pushStep(ACT_HOP, -1);
      pushStep(ACT_IDLE, -1);
      break;
    case ROUT_BURROW:
      break;
    case ROUT_WANDER:
      pushStep(ACT_WALK, -2);
      pushStep(ACT_FORAGE, -1);
      pushStep(ACT_IDLE, -1);
      pushStep(ACT_HOP, -1);
      pushStep(ACT_WALK, -2);
      break;
    case ROUT_OFF:
      pushStep(ACT_OFFSCREEN, -1);
      pushStep(ACT_IDLE, -1);
      break;
    case ROUT_NAP:
      pushStep(ACT_WALK, 5);
      pushStep(ACT_NAP, 5);
      pushStep(ACT_WALK, -2);
      pushStep(ACT_IDLE, -1);
      break;
    case ROUT_WATCH:
      pushStep(ACT_WALK, 2);
      pushStep(ACT_SIT, 2);
      pushStep(ACT_LOOK, 2);
      pushStep(ACT_IDLE, -1);
      break;
    case ROUT_DRINK:
      pushStep(ACT_WALK, 4);
      pushStep(ACT_DRINK, 4);
      pushStep(ACT_LOOK, 4);
      break;
    case ROUT_DIG:
      pushStep(ACT_WALK, 1);
      pushStep(ACT_DIG, 1);
      pushStep(ACT_WALK, -2);
      break;
    default: break;
  }
}

static Rout chooseRout(Mood mood) {
  bool night = wantedTod() == TOD_NIGHT;
  const Rout* list = nullptr;
  int n = 0;
  static const Rout HAPPY_D[] = {ROUT_WANDER, ROUT_WANDER, ROUT_WANDER, ROUT_WANDER, ROUT_READ,
                                 ROUT_READ,   ROUT_WATCH,  ROUT_WATCH,  ROUT_MEAL,   ROUT_DRINK,
                                 ROUT_OFF,    ROUT_OFF,    ROUT_DIG,    ROUT_BURROW};
  static const Rout HAPPY_N[] = {ROUT_NAP,  ROUT_NAP,    ROUT_NAP, ROUT_BURROW, ROUT_BURROW,
                                 ROUT_BURROW, ROUT_WANDER, ROUT_WANDER, ROUT_READ, ROUT_OFF, ROUT_WATCH};
  static const Rout HUNGRY_D[] = {ROUT_MEAL, ROUT_MEAL, ROUT_MEAL, ROUT_MEAL, ROUT_MEAL,
                                  ROUT_DRINK, ROUT_DRINK, ROUT_WANDER, ROUT_DIG};
  static const Rout HUNGRY_N[] = {ROUT_MEAL, ROUT_MEAL, ROUT_MEAL, ROUT_NAP, ROUT_NAP,
                                  ROUT_BURROW, ROUT_BURROW, ROUT_DRINK};
  static const Rout SICK_D[] = {ROUT_WATCH, ROUT_WATCH, ROUT_NAP,    ROUT_NAP,
                                ROUT_BURROW, ROUT_BURROW, ROUT_BURROW, ROUT_READ};
  static const Rout SICK_N[] = {ROUT_NAP,    ROUT_NAP,    ROUT_NAP, ROUT_BURROW,
                                ROUT_BURROW, ROUT_BURROW, ROUT_BURROW, ROUT_WATCH};
  if (mood == MOOD_SICK) {
    list = night ? SICK_N : SICK_D;
    n = night ? (int)(sizeof SICK_N / sizeof SICK_N[0]) : (int)(sizeof SICK_D / sizeof SICK_D[0]);
  } else if (mood == MOOD_HUNGRY) {
    list = night ? HUNGRY_N : HUNGRY_D;
    n = night ? (int)(sizeof HUNGRY_N / sizeof HUNGRY_N[0]) : (int)(sizeof HUNGRY_D / sizeof HUNGRY_D[0]);
  } else {
    list = night ? HAPPY_N : HAPPY_D;
    n = night ? (int)(sizeof HAPPY_N / sizeof HAPPY_N[0]) : (int)(sizeof HAPPY_D / sizeof HAPPY_D[0]);
  }
  for (int tries = 0; tries < 6; tries++) {
    Rout r = list[rndi(n)];
    if (r != (Rout)br.lastRout) return r;
  }
  return list[rndi(n)];
}

static void beginStep(Mood mood);
static void startRoutine(Mood mood);
static void startGap(Mood mood);
static void finishCurrent(Mood mood);

// Ground in front of the hole. Only the burrow sequence may stop here.
static bool inBurrowZone(float x, float y) {
  return fabsf(x - WORLD_BURROW_X) <= 14.f && y >= 90.f && y <= 112.f;
}

// Closest point just outside the zone. Y is always on the walkable band.
static void placeOutside(float x, float y, float* ox, float* oy) {
  const float margin = 2.f;
  float left = (float)WORLD_BURROW_X - 14.f;
  float right = (float)WORLD_BURROW_X + 14.f;
  float dL = x - left;
  float dR = right - x;
  float dB = 112.f - y;
  if (dB <= dL && dB <= dR) {
    *ox = x;
    *oy = 112.f + margin;
  } else if (dL <= dR) {
    *ox = left - margin;
    *oy = y;
  } else {
    *ox = right + margin;
    *oy = y;
  }
  *oy = clampFeet(*oy);
  if (inBurrowZone(*ox, *oy)) {
    *ox = dL <= dR ? left - margin : right + margin;
    *oy = clampFeet(y);
  }
}

static bool segHitsZone(float x0, float y0, float x1, float y1) {
  for (int i = 0; i <= 10; i++) {
    float u = i / 10.f;
    if (inBurrowZone(x0 + (x1 - x0) * u, y0 + (y1 - y0) * u)) return true;
  }
  return false;
}

static void shoveOutOfZone() {
  placeOutside(br.tx, br.ty, &br.tx, &br.ty);
}

static void planRoute() {
  br.hasVia = false;
  if (br.bph != 0) return;
  if (inBurrowZone(br.tx, br.ty)) shoveOutOfZone();
  if (!segHitsZone(br.x, br.y, br.tx, br.ty)) return;
  br.viaX = br.x;
  br.viaY = 118.f;
  if (inBurrowZone(br.viaX, br.viaY) || segHitsZone(br.x, br.y, br.viaX, br.viaY)) {
    br.viaX = br.x < WORLD_BURROW_X ? (float)WORLD_BURROW_X - 26.f : (float)WORLD_BURROW_X + 26.f;
    br.viaY = 118.f;
  }
  br.hasVia = true;
}

static bool aimSpot(Act a, Mood mood, int spot) {
  if (spot == -3) spot = spotFor(a, mood);
  if (spot == -2) {
    for (int i = 0; i < 8; i++) {
      int s = 1 + rndi(5);
      br.tx = clampWalkX((float)spotX(s));
      br.ty = clampFeet((float)spotY(s));  // Y only
      if (!inBurrowZone(br.tx, br.ty)) return true;
    }
    shoveOutOfZone();
    br.tx = clampWalkX(br.tx);
    return true;
  }
  if (spot < 0) return false;
  br.tx = clampWalkX((float)spotX(spot));
  br.ty = clampFeet((float)spotY(spot));  // Y only
  if (br.bph == 0 && inBurrowZone(br.tx, br.ty)) shoveOutOfZone();
  return true;
}

static const float PECK_TT = 4.f * 0.09f;  // forage frame with the beak lowest

static void spawnPeckBits(Act a);

static void beginGroundFeed(Act a) {
  br.t = 0;
  br.stillFor = 0;
  if (a == ACT_FORAGE) {
    br.sub = 0;
    br.hops = 2 + rndi(2);
    br.dur = rndf(0.8f, 1.5f);
    if (br.dir != DIR_L && br.dir != DIR_R) br.dir = rndi(2) ? DIR_L : DIR_R;
  } else if (a == ACT_DIG) {
    br.sub = 1;
    br.hops = 4;
    br.dur = 0.12f;
    if (br.dir != DIR_L && br.dir != DIR_R) br.dir = DIR_L;
  } else if (a == ACT_DRINK) {
    br.sub = 1;
    br.hops = 3;
    br.dur = 0.15f;
    br.dir = WORLD_DISH_X >= br.x ? DIR_R : DIR_L;
  } else {
    br.sub = 1;
    br.hops = 3;
    br.dur = 0.15f;
    br.dir = WORLD_BOWL_X >= br.x ? DIR_R : DIR_L;
  }
  if (a != ACT_FORAGE) spawnPeckBits(a);
}

static void armAct(Act a, Mood mood, int spot, bool script) {
  if (script) {
    br.scripted = true;
    br.rout = ROUT_NONE;
    br.nstep = 0;
    br.step = 0;
  }
  br.act = a;
  br.t = 0;
  br.trans = 0;
  br.exitHold = false;
  br.hasVia = false;
  br.hops = (a == ACT_HOPS) ? 3 : 0;
  br.sub = 0;
  if (a == ACT_HOP || a == ACT_HOPS || a == ACT_SPIN || a == ACT_WAVE)
    br.hopReadyAt = millis() + 20000;

  if (a == ACT_OFFSCREEN) {
    br.side = rndi(2) ? -1 : 1;
    br.tx = offscreenExitX(br.side);
    br.ty = clampFeet(br.y);  // Y only — never clamp offscreen X
    br.phase = PH_GOTO;
    br.sub = 0;
    br.markX = br.x;
    br.markY = br.y;
    br.stillFor = 0;
    br.walkedFor = 0;
    faceTarget();
    Serial.printf("[act] %s\n", ACT_NAME[a]);
    Serial.printf("offscreen: exit %c\n", br.side < 0 ? 'L' : 'R');
    return;
  }

  bool travel = false;
  if (aimSpot(a, mood, spot)) {
    br.tx = clampWalkX(br.tx);
    float dx = br.tx - br.x, dy = br.ty - br.y;
    travel = dx * dx + dy * dy > 9.f;
  }
  if (br.bph == 0 && inBurrowZone(br.tx, br.ty)) shoveOutOfZone();
  if (br.bph == 0) {
    br.ty = clampFeet(br.ty);  // Y only
    br.tx = clampWalkX(br.tx);
  }
  if (br.bph == 0 && inBurrowZone(br.x, br.y)) {
    float keepX = br.tx, keepY = br.ty;
    placeOutside(br.x, br.y, &br.viaX, &br.viaY);
    br.tx = keepX;
    br.ty = clampFeet(keepY);
    if (inBurrowZone(br.tx, br.ty)) placeOutside(br.x, br.y, &br.tx, &br.ty);
    br.hasVia = true;
    travel = true;
  } else if (travel) {
    planRoute();
  }
  if (br.bph == 0 && br.hasVia) br.viaY = clampFeet(br.viaY);
  if (a == ACT_WALK && !travel) {
    br.lastAct = ACT_WALK;
    if (script) {
      br.scripted = false;
      startRoutine(mood);
    } else {
      br.step++;
      beginStep(mood);
    }
    return;
  }
  if (travel) {
    br.phase = PH_GOTO;
    br.markX = br.x;
    br.markY = br.y;
    br.stillFor = 0;
    br.walkedFor = 0;
    faceTarget();
    Serial.println("[act] walk");
    return;
  }
  if (seated(a)) {
    br.seat = a;
    br.trans = 1;
    br.phase = PH_ACT;
    br.dur = 0.26f;
    br.t = 0;
    Serial.println("[act] sit-down");
    return;
  }
  br.phase = PH_ACT;
  if (a == ACT_BURROW) {
    br.dir = DIR_U;
    br.dur = 0.8f;
  } else if (a == ACT_FORAGE || a == ACT_EAT || a == ACT_DRINK || a == ACT_DIG) {
    beginGroundFeed(a);
  } else {
    br.dur = rollDur(a, br.rout == ROUT_GAP);
  }
  Serial.printf("[act] %s\n", ACT_NAME[a]);
}

static void burrowGoExit();
static void beginEvent(Act a);
static void beginAct(Act a, Mood mood) {
  if (br.bph == 1) br.bph = 0;
  else if (br.bph != 0) {
    br.pendingOn = true;
    br.pendingAct = a;
    br.pendingScript = true;
    br.fastExit = true;
    if (br.bph == 2 || br.bph == 3) burrowGoExit();
    return;
  }
  armAct(a, mood, -3, true);
}

static void beginStep(Mood mood) {
  if (mood == MOOD_DEAD || br.phase == PH_DEAD) return;
  while (br.step < br.nstep) {
    Act a = br.queue[br.step];
    if ((a == ACT_HOP || a == ACT_HOPS || a == ACT_SPIN) && millis() < br.hopReadyAt) {
      br.step++;
      continue;
    }
    if (a == br.lastAct && a != ACT_WALK) {
      br.step++;
      continue;
    }
    if (seated(br.lastAct) && a != ACT_WALK) {
      // After sitting, must walk before anything else (keep remaining queue).
      armAct(ACT_WALK, mood, -2, false);
      return;
    }
    if (seated(a) && seated(br.lastAct)) {
      br.step++;
      continue;
    }
    armAct(a, mood, br.qspot[br.step], false);
    return;
  }
  if (seated(br.lastAct)) {
    br.step = 0;
    br.nstep = 0;
    pushStep(ACT_WALK, -2);
    pushStep(ACT_IDLE, -1);
    armAct(ACT_WALK, mood, -2, false);
    return;
  }
  if (br.rout == ROUT_GAP || br.lastAct == ACT_IDLE) startRoutine(mood);
  else startGap(mood);
}

static void startRoutine(Mood mood) {
  if (mood == MOOD_DEAD || br.phase == PH_DEAD || deadWorld) return;
  Rout r = chooseRout(mood);
  br.rout = r;
  br.lastRout = r;
  br.scripted = false;
  fillRout(r);
  Serial.printf("[routine] %s\n", ROUT_NAME[r]);
  if (r == ROUT_BURROW) {
    br.bph = 1;
    br.act = ACT_BURROW;
    br.phase = PH_GOTO;
    br.trans = 0;
    br.exitHold = false;
    br.sub = 0;
    br.fastExit = false;
    br.pendingOn = false;
    br.hasVia = false;
    br.t = 0;
    br.nstep = 0;
    br.tx = (float)WORLD_BURROW_X;
    br.ty = (float)WORLD_GROUND_Y_MIN;
    br.markX = br.x;
    br.markY = br.y;
    br.stillFor = 0;
    br.walkedFor = 0;
    br.dir = br.tx < br.x ? DIR_L : DIR_R;
    Serial.println("burrow: approach");
    return;
  }
  beginStep(mood);
}

static void startGap(Mood mood) {
  if (mood == MOOD_DEAD || br.phase == PH_DEAD || deadWorld) return;
  br.rout = ROUT_GAP;
  br.scripted = false;
  fillRout(ROUT_GAP);
  Serial.println("[routine] gap");
  beginStep(mood);
}

static void finishCurrent(Mood mood) {
  if (br.act == ACT_HOPS && br.hops > 1) {
    br.hops--;
    br.t = 0;
    br.dur = 0.35f;
    br.exitHold = false;
    return;
  }
  br.lastAct = br.act;
  br.exitHold = false;
  if (seated(br.act)) {
    br.seat = br.act;
    br.step++;
    br.trans = 2;
    br.phase = PH_ACT;
    br.t = 0;
    br.dur = 0.34f;
    Serial.println("[act] stand-up");
    return;
  }
  if (br.scripted) {
    br.scripted = false;
    startRoutine(mood);
    return;
  }
  br.step++;
  beginStep(mood);
}

static void emerge() {
  if (br.act == ACT_OFFSCREEN && (kiwiFullyOffscreen() || br.phase == PH_ACT)) {
    br.x = clampWalkX(br.x < 64.f ? 18.f : 110.f);
    br.y = clampFeet(br.y);
  }
  br.sub = 0;
}

static void burrowGoExit() {
  if (br.bph == 4 || br.bph == 5) return;
  br.bph = 4;
  br.dir = DIR_D;
  br.sub = 2;
  br.phase = PH_ACT;
  br.t = 0;
  Serial.println("burrow: exit");
}

static void burrowClear(Mood mood) {
  Act pend = br.pendingAct;
  bool pendOn = br.pendingOn;
  bool pendScript = br.pendingScript;
  br.bph = 0;
  br.fastExit = false;
  br.pendingOn = false;
  br.hasVia = false;
  br.act = ACT_WALK;
  br.lastAct = ACT_WALK;
  br.phase = PH_ACT;
  br.rout = ROUT_NONE;
  br.nstep = 0;
  Serial.println("burrow: clear");
  if (pendOn) {
    if (pendScript) beginAct(pend, mood);
    else beginEvent(pend);
  } else if (!deadWorld && mood != MOOD_DEAD) {
    startGap(mood);
  }
}

static bool walkWatch(Mood mood, float dt) {
  // Never abort an offscreen run — waiting off-screen is intentional.
  if (br.act == ACT_OFFSCREEN) return false;
  float dx = br.x - br.markX, dy = br.y - br.markY;
  if (dx * dx + dy * dy >= 0.25f) {
    br.markX = br.x;
    br.markY = br.y;
    br.stillFor = 0;
  } else {
    br.stillFor += dt;
  }
  br.walkedFor += dt;
  if (br.stillFor < 1.f && br.walkedFor < 8.f) return false;
  Serial.printf("watchdog: stuck in %s\n", ACT_NAME[br.act]);
  br.bph = 0;
  br.hasVia = false;
  br.exitHold = false;
  br.pendingOn = false;
  br.fastExit = false;
  br.trans = 0;
  br.scripted = false;
  br.phase = PH_ACT;
  br.act = ACT_IDLE;
  startRoutine(mood);
  return true;
}

static void tickBurrow(Mood mood, float dt) {
  const float entranceY = (float)WORLD_GROUND_Y_MIN;
  const float holeY = (float)WORLD_BURROW_Y - 3.f;
  float speed = br.fastExit ? 170.f : 80.f;
  br.t += dt;

  if (br.bph == 1) {
    br.tx = (float)WORLD_BURROW_X;
    br.ty = entranceY;
    br.phase = PH_GOTO;
    br.act = ACT_BURROW;
    if (walkWatch(mood, dt)) return;
    float dx = br.tx - br.x, dy = br.ty - br.y;
    float dist = sqrtf(dx * dx + dy * dy);
      if (dist <= 1.5f) {
      br.x = br.tx;
      br.y = br.ty;
      br.bph = 2;
      br.dir = DIR_U;
      br.sub = 0;
      br.phase = PH_ACT;
      br.t = 0;
      br.y -= (br.fastExit ? 170.f : 80.f) * dt;
      if (br.y < holeY) br.y = holeY;
      Serial.println("burrow: enter");
    } else {
      float step = 110.f * dt;
      if (dist <= step) {
        br.x = br.tx;
        br.y = br.ty;
      } else {
        br.x += dx / dist * step;
        br.y += dy / dist * step;
      }
      br.y = clampFeet(br.y);
      br.dir = fabsf(dx) >= fabsf(dy) ? (dx < 0 ? DIR_L : DIR_R) : (dy < 0 ? DIR_U : DIR_D);
    }
    return;
  }

  if (br.bph == 2) {
    br.dir = DIR_U;
    br.sub = 0;
    br.phase = PH_ACT;
    br.act = ACT_BURROW;
    br.x = (float)WORLD_BURROW_X;
    if (br.fastExit) {
      burrowGoExit();
      return;
    }
    br.y -= speed * dt;
    if (br.y < holeY) br.y = holeY;
    if (br.y <= holeY) {
      br.bph = 3;
      br.sub = 1;
      br.t = 0;
      br.dur = rndf(4.f, 8.f);
      Serial.println("burrow: hidden");
    }
    return;
  }

  if (br.bph == 3) {
    br.x = (float)WORLD_BURROW_X;
    br.y = holeY;
    br.sub = 1;
    br.phase = PH_ACT;
    if (br.fastExit || br.t >= br.dur) burrowGoExit();
    return;
  }

  if (br.bph == 4) {
    br.dir = DIR_D;
    br.sub = 2;
    br.phase = PH_ACT;
    br.act = ACT_BURROW;
    br.x = (float)WORLD_BURROW_X;
    br.y += speed * dt;
    if (br.y >= entranceY) {
      br.y = entranceY;
      br.bph = 5;
      placeOutside(br.x, br.y, &br.tx, &br.ty);
      br.ty = clampFeet(br.ty);
      br.dir = br.tx < br.x ? DIR_L : DIR_R;
      br.phase = PH_GOTO;
      br.markX = br.x;
      br.markY = br.y;
      br.stillFor = 0;
      br.walkedFor = 0;
      br.t = 0;
    }
    return;
  }

  if (br.bph == 5) {
    br.phase = PH_GOTO;
    br.act = ACT_BURROW;
    br.ty = clampFeet(br.ty);
    if (walkWatch(mood, dt)) return;
    float dx = br.tx - br.x, dy = br.ty - br.y;
    float dist = sqrtf(dx * dx + dy * dy);
    float step = speed * dt;
    if (dist <= step || dist <= 1.5f) {
      br.x = br.tx;
      br.y = br.ty;
    } else {
      br.x += dx / dist * step;
      br.y += dy / dist * step;
    }
    br.y = clampFeet(br.y);
    br.dir = fabsf(br.tx - br.x) >= fabsf(br.ty - br.y) ? (br.tx < br.x ? DIR_L : DIR_R)
                                                        : (br.ty < br.y ? DIR_U : DIR_D);
    if (!inBurrowZone(br.x, br.y)) burrowClear(mood);
  }
}

static void beginEvent(Act a) {
  if (br.bph == 1) {
    br.bph = 0;
  } else if (br.bph != 0) {
    br.pendingOn = true;
    br.pendingAct = a;
    br.pendingScript = false;
    br.fastExit = true;
    if (br.bph == 2 || br.bph == 3) burrowGoExit();
    return;
  }
  emerge();
  br.rout = ROUT_NONE;
  br.hasVia = false;
  br.scripted = false;
  br.trans = 0;
  br.exitHold = false;
  br.nstep = 0;
  br.act = a;
  br.phase = PH_EVENT;
  br.t = 0;
  br.fallReady = false;
  br.markX = br.x;
  br.markY = br.y;
  br.stillFor = 0;
  br.walkedFor = 0;
  if (a == ACT_FED) {
    br.hopReadyAt = millis() + 20000;
    br.tx = (float)WORLD_BOWL_X;
    br.ty = clampFeet((float)WORLD_BOWL_Y);
  } else if (a == ACT_DIE || a == ACT_HATCH) {
    if (inBurrowZone(br.x, br.y)) {
      br.x = (float)WORLD_BURROW_X + 28.f;
      br.y = clampFeet(112.f);
    }
    br.tx = br.x;
    br.ty = br.y;
  }
  Serial.printf("[act] %s\n", ACT_NAME[a]);
  Serial.printf("[anim] play %s\n", ACT_NAME[a]);
}

static bool nearTarget() {
  float ty = (br.bph == 2 || br.bph == 4) ? br.ty : clampFeet(br.ty);
  float dx = br.tx - br.x, dy = ty - br.y;
  return dx * dx + dy * dy <= 1.5f * 1.5f;
}

static void stepToward(Mood mood, float dt) {
  float speed = 100.f;
  if (mood == MOOD_HUNGRY) speed = 70.f;
  if (mood == MOOD_SICK) speed = 36.f;
  if (br.act == ACT_FED) speed = 140.f;
  if (br.act == ACT_OFFSCREEN) speed = mood == MOOD_SICK ? 90.f : 150.f;
  bool off = br.act == ACT_OFFSCREEN;
  if (br.bph != 2 && br.bph != 4) {
    br.ty = clampFeet(br.ty);  // Y only
    if (br.hasVia) br.viaY = clampFeet(br.viaY);
    if (!off) {
      br.tx = clampWalkX(br.tx);
      if (br.hasVia) br.viaX = clampWalkX(br.viaX);
    }
  }
  float gx = br.hasVia ? br.viaX : br.tx;
  float gy = br.hasVia ? br.viaY : br.ty;
  float dx = gx - br.x, dy = gy - br.y;
  float dist = sqrtf(dx * dx + dy * dy);
  float step = speed * dt;
  if (dist <= step || dist < 0.01f) {
    br.x = gx;
    br.y = gy;
    if (br.hasVia) br.hasVia = false;
  } else {
    br.x += dx / dist * step;
    br.y += dy / dist * step;
  }
  // Ground band: Y only. Never clamp X (offscreen must leave the screen).
  if (br.bph != 2 && br.bph != 4) br.y = clampFeet(br.y);
  dx = (br.hasVia ? br.viaX : br.tx) - br.x;
  dy = (br.hasVia ? br.viaY : br.ty) - br.y;
  if (fabsf(dx) >= fabsf(dy)) br.dir = dx < 0 ? DIR_L : DIR_R;
  else br.dir = dy < 0 ? DIR_U : DIR_D;
}

static float hopDy(float t) {
  if (t < 0.06f) return 1.f;
  if (t < 0.18f) return 1.f + (t - 0.06f) / 0.12f * -10.f;
  if (t < 0.29f) return -9.f * (1.f - (t - 0.18f) / 0.11f);
  if (t < 0.35f) return 1.f;
  return 0.f;
}

static Mood shownMood(const PetView& v) {
  if (br.moodLock >= 0 && br.moodLock <= (int)MOOD_DEAD) return (Mood)br.moodLock;
  return v.s.mood;
}

struct Mote {
  float x, y, vx, vy, life;
  uint16_t col;
};
static Mote motes[8];

static void puff(float x, float y, int n, float vx, float vy, uint16_t col) {
  for (int k = 0; k < n; k++) {
    int slot = -1;
    for (int i = 0; i < 8; i++)
      if (motes[i].life <= 0.f) {
        slot = i;
        break;
      }
    if (slot < 0) slot = k % 8;
    motes[slot].x = x + (k - n / 2);
    motes[slot].y = y;
    motes[slot].vx = vx + (k - 1) * 4.f;
    motes[slot].vy = vy;
    motes[slot].life = 0.45f;
    motes[slot].col = col;
  }
}

static void spawnPeckBits(Act a) {
  int dir = br.dir == DIR_L ? -1 : 1;
  float bx = br.x + dir * 8.f;
  float by = br.y - 1.f;
  if (a == ACT_FORAGE) {
    puff(bx, by, 2 + rndi(2), dir * 4.f, -18.f, WORLD_PAL_DAY[W_DIRT]);
    if (rndi(2)) motes[0].col = WORLD_PAL_DAY[W_GRASS_HI];
  } else if (a == ACT_DIG) {
    puff(bx, by, 3, -dir * 28.f, -14.f, WORLD_PAL_DAY[W_DIRT]);
  } else if (a == ACT_DRINK) {
    puff((float)WORLD_DISH_X, (float)WORLD_DISH_Y - 2.f, 2, 0.f, -10.f, WORLD_PAL_DAY[W_WATER]);
  } else {
    puff((float)WORLD_BOWL_X, (float)WORLD_BOWL_Y - 2.f, 2, 0.f, -8.f, WORLD_PAL_DAY[W_GOLD]);
  }
}

static void stepMotes(float dt) {
  for (int i = 0; i < 8; i++) {
    if (motes[i].life <= 0.f) continue;
    motes[i].life -= dt;
    motes[i].vy += 48.f * dt;
    motes[i].x += motes[i].vx * dt;
    motes[i].y += motes[i].vy * dt;
  }
}

static void tickGround(Mood mood, float dt) {
  br.t += dt;
  br.stillFor += dt;
  if (br.act == ACT_FORAGE && br.sub == 0) {
    int dir = br.dir == DIR_L ? -1 : 1;
    float nx = br.x + dir * 8.f * dt;
    bool blocked = nx < 8.f || nx > 120.f || inBurrowZone(nx, br.y);
    if (blocked) {
      br.dir = dir < 0 ? DIR_R : DIR_L;
      dir = br.dir == DIR_L ? -1 : 1;
      nx = br.x + dir * 8.f * dt;
      blocked = nx < 8.f || nx > 120.f || inBurrowZone(nx, br.y);
    }
    if (!blocked) br.x = nx;
    br.y = clampFeet(br.y);
    if (blocked || br.stillFor >= 5.f || br.t >= br.dur) {
      br.sub = 1;
      br.t = 0;
      br.dur = 0.15f;
      spawnPeckBits(ACT_FORAGE);
    }
    return;
  }
  if (br.act == ACT_FORAGE && br.stillFor >= 5.f && br.sub != 3) {
    br.sub = 3;
    br.t = 0;
    br.dur = 0.7f;
    return;
  }
  if (br.sub == 1) {
    if (br.t >= br.dur) {
      br.sub = 2;
      br.t = 0;
      br.dur = br.act == ACT_DIG ? 0.12f : 0.22f;
    }
    return;
  }
  if (br.sub == 2) {
    if (br.t < br.dur) return;
    br.hops--;
    bool more = br.hops > 0 && !(br.act == ACT_FORAGE && br.stillFor >= 4.2f);
    if (br.act == ACT_FORAGE && more) {
      br.sub = 0;
      br.t = 0;
      br.dur = rndf(0.8f, 1.5f);
      float left = 4.2f - br.stillFor;
      if (left < br.dur) br.dur = left > 0.35f ? left : 0.35f;
    } else if (br.act == ACT_FORAGE) {
      br.sub = 3;
      br.t = 0;
      br.dur = 0.7f;
    } else if (more) {
      br.sub = 1;
      br.t = 0;
      br.dur = br.act == ACT_DIG ? 0.12f : 0.15f;
      spawnPeckBits(br.act);
    } else {
      finishCurrent(mood);
    }
    return;
  }
  if (br.sub == 3 && br.t >= br.dur) finishCurrent(mood);
}

void sceneBegin() {
  copyPal(active, WORLD_PAL_DAY);
  applyStarWater();
  cacheDirty = true;
  br.x = 68;
  br.y = clampFeet(112);
  br.dir = DIR_R;
  br.phase = PH_ACT;
  br.act = ACT_IDLE;
  br.dur = 2.f;
  br.rout = ROUT_NONE;
  br.lastRout = ROUT_NONE;
  br.lastAct = ACT_WALK;
  br.trans = 0;
  br.scripted = false;
  br.hopReadyAt = 0;
  br.bph = 0;
  br.fastExit = false;
  br.pendingOn = false;
  br.hasVia = false;
  br.moodLock = -1;
  br.todLock = TOD_AUTO;
  br.rng = 0xA11CEu;
  shownTod = TOD_DAY;
  Serial.println("[anim] 1-9 a b c e o w | m mood | d death | h hatch | f fed | r reject | t time");
}

void sceneCommand(char c) {
  Act a = ACT_IDLE;
  bool known = true;
  switch (c) {
    case '1': a = ACT_WALK; break;
    case '2': a = ACT_IDLE; break;
    case '3': a = ACT_HOP; break;
    case '4': a = ACT_HOPS; break;
    case '5': a = ACT_LOOK; break;
    case '6': a = ACT_FORAGE; break;
    case '7': a = ACT_EAT; break;
    case '8': a = ACT_DRINK; break;
    case '9': a = ACT_READ; break;
    case 'a': a = ACT_SPIN; break;
    case 'b': a = ACT_NAP; break;
    case 'c': a = ACT_SIT; break;
    case 'e': a = ACT_DIG; break;
    case 'o': a = ACT_OFFSCREEN; break;
    case 'w': a = ACT_WAVE; break;
    case 'f':
      beginEvent(ACT_FED);
      soundPlay(CUE_CHIRP);
      return;
    case 'r':
      beginEvent(ACT_REJECT);
      soundPlay(CUE_BUZZ);
      return;
    case 'd':
      br.moodLock = MOOD_DEAD;
      br.deadLatched = false;
      br.fallReady = false;
      startFade(WORLD_PAL_DEAD, 1.5f, 1);
      Serial.println("[anim] mood dead");
      return;
    case 'h':
      br.moodLock = MOOD_HAPPY;
      br.deadLatched = false;
      br.fallReady = false;
      startFade(PAL_OF[wantedTod()], 2.f, 2);
      beginEvent(ACT_HATCH);
      soundPlay(CUE_BOOT);
      Serial.println("[anim] hatch");
      return;
    case 'm':
      br.moodLock++;
      if (br.moodLock > (int)MOOD_DEAD) br.moodLock = -1;
      if (br.moodLock == (int)MOOD_DEAD) {
        br.deadLatched = false;
        br.fallReady = false;
        startFade(WORLD_PAL_DEAD, 1.5f, 1);
      } else if (br.phase == PH_DEAD || deadWorld) {
        startFade(PAL_OF[wantedTod()], 2.f, 2);
        br.phase = PH_ACT;
        br.act = ACT_IDLE;
        br.rout = ROUT_NONE;
        br.trans = 0;
      }
      Serial.printf("[anim] mood %s\n",
                    br.moodLock < 0 ? "server" : stateMoodName((Mood)br.moodLock));
      return;
    case 't':
      br.todLock = (br.todLock + 1) % 4;
      if (!deadWorld) snapPal(PAL_OF[wantedTod()], false);
      Serial.printf("[time] %s\n", br.todLock == TOD_DAY     ? "day"
                                   : br.todLock == TOD_GOLD  ? "golden"
                                   : br.todLock == TOD_NIGHT ? "night"
                                                             : "auto");
      return;
    default: known = false; break;
  }
  if (!known || c == '\n' || c == '\r') return;
  if (br.phase == PH_DEAD || br.phase == PH_FADE) return;
  Serial.printf("[anim] key %c %s\n", c, ACT_NAME[a]);
  beginAct(a, br.moodLock < 0 ? MOOD_HAPPY : (Mood)br.moodLock);
}

void sceneGreet() {
  if (br.phase == PH_DEAD || br.phase == PH_FADE || br.act == ACT_DIE || br.act == ACT_HATCH) return;
  br.greet = true;
}

static void drawActor(uint16_t* dst, int feetX, int feetY, int dy, Mood mood) {
  int x = feetX;
  if (mood == MOOD_SICK && br.phase != PH_DEAD && br.act != ACT_DIE)
    x += (int)(sinf(br.t * 28.f) * 1.2f);
#if KIWI_HAS_SPRITES
  uint8_t clip = (uint8_t)idleClip(br.dir);
  bool mirror = false;
  bool flipV = false;
  bool loop = true;
  bool reverse = false;
  float tt = br.t;
  Act a = (br.phase == PH_GOTO) ? ACT_WALK : br.act;
  if (br.trans) {
    Dir face = br.dir == DIR_U ? DIR_D : br.dir;
    clip = (uint8_t)idleClip(face);
    loop = false;
    tt = 0;
  } else if (seated(a) && br.sitPose) {
    loop = false;
    if (br.sitPose == POSE_FRONT) {
      clip = CLIP_SIT_FRONT;
      tt = SIT_TT_FRONT;
    } else if (br.sitPose == POSE_SIDE) {
      clip = CLIP_SIT_FRONT;
      tt = SIT_TT_SIDE;
    } else {
      clip = CLIP_SIT_BACK;
      tt = SIT_TT_BACK;
    }
  } else if (br.bph == 2) {
    clip = (uint8_t)CLIP_WALK_AWAY;
  } else if (br.bph == 4) {
    clip = (uint8_t)CLIP_WALK_TOWARD;
  } else if (br.bph == 1 || br.bph == 5) {
    clip = (uint8_t)walkClip(br.dir == DIR_L ? DIR_L : DIR_R);
  } else if (a == ACT_WALK || br.phase == PH_GOTO) clip = (uint8_t)walkClip(br.dir);
  else if (a == ACT_HOP || a == ACT_HOPS || a == ACT_WAVE) {
    clip = (a == ACT_WAVE) ? (uint8_t)CLIP_ALERT_FRONT : (uint8_t)idleClip(br.dir);
    loop = false;
    tt = 0;
  } else if (a == ACT_LOOK) {
    static const uint8_t seq[] = {CLIP_ALERT_LEFT, CLIP_ALERT_BACK, CLIP_ALERT_FRONT, CLIP_ALERT_LEFT};
    int step = (int)(br.t / 0.45f) % 4;
    clip = seq[step];
    mirror = step == 3;
  } else if (a == ACT_FORAGE && br.sub == 0) {
    clip = CLIP_FORAGE_RIGHT;
    mirror = br.dir == DIR_L;
    loop = true;
    tt = br.t;
  } else if ((a == ACT_FORAGE || a == ACT_EAT || a == ACT_DRINK || a == ACT_DIG) && br.sub == 1) {
    clip = CLIP_FORAGE_RIGHT;
    mirror = br.dir == DIR_L;
    loop = false;
    tt = PECK_TT;
  } else if ((a == ACT_FORAGE || a == ACT_EAT || a == ACT_DRINK || a == ACT_DIG) && br.sub == 2) {
    clip = (uint8_t)idleClip(br.dir == DIR_L ? DIR_L : DIR_R);
    loop = false;
    tt = 0;
  } else if (a == ACT_FORAGE && br.sub == 3) {
    static const uint8_t seq[] = {CLIP_ALERT_LEFT, CLIP_ALERT_FRONT, CLIP_ALERT_LEFT};
    int step = (int)(br.t / 0.24f) % 3;
    clip = seq[step];
    mirror = step == 2;
    loop = false;
    tt = 0;
  } else if (a == ACT_FED && br.t > 0.35f && br.t < 1.15f) {
    float cyc = br.t - 0.35f;
    cyc = cyc - floorf(cyc / 0.5f) * 0.5f;
    if (cyc < 0.15f) {
      clip = CLIP_FORAGE_RIGHT;
      mirror = WORLD_BOWL_X < br.x;
      loop = false;
      tt = PECK_TT;
    } else {
      clip = (uint8_t)idleClip(DIR_R);
      loop = false;
      tt = 0;
    }
  } else if (a == ACT_SPIN) {
    static const uint8_t seq[] = {CLIP_IDLE_FRONT, CLIP_IDLE_RIGHT, CLIP_IDLE_BACK, CLIP_IDLE_LEFT};
    clip = seq[(int)(br.t / 0.08f) % 4];
  } else if (a == ACT_REJECT) clip = CLIP_ALERT_FRONT;
  else if (a == ACT_DIE || br.phase == PH_DEAD) {
    clip = br.dir == DIR_L ? CLIP_IDLE_LEFT : CLIP_IDLE_RIGHT;
    if (br.phase == PH_DEAD || br.t > 0.4f) flipV = true;
    loop = false;
    tt = 0;
  } else if (a == ACT_HATCH) {
    if (br.t < 1.45f) return;
    clip = CLIP_IDLE_FRONT;
    loop = false;
    tt = 0;
  } else if (a == ACT_BURROW) {
    clip = (uint8_t)(br.sub == 2 ? CLIP_WALK_TOWARD : CLIP_WALK_AWAY);
  }
  if (fabsf((float)feetX - WORLD_BURROW_X) <= 24.f && br.bph != 2) {
    if (clip == CLIP_IDLE_BACK) clip = CLIP_IDLE_FRONT;
    else if (clip == CLIP_ALERT_BACK) clip = CLIP_ALERT_FRONT;
    else if (clip == CLIP_SIT_BACK) clip = CLIP_SIT_FRONT;
  }
  if ((br.bph == 2 || br.bph == 4) && feetY < 98) holeClip = 1;
  blitKiwi(dst, clip, tt, x, feetY + dy, mirror, flipV, loop, mood == MOOD_SICK, reverse);
  if (br.sitPose == POSE_FRONT && seated(a) && br.trans == 0 && fmodf(br.t, 3.8f) < 0.12f) {
    uint16_t lid = 0x7a05;
    int fy = feetY + dy;
    putPx(dst, feetX - 4, fy - 7, lid);
    putPx(dst, feetX - 3, fy - 7, lid);
    putPx(dst, feetX - 4, fy - 6, lid);
    putPx(dst, feetX - 3, fy - 6, lid);
    putPx(dst, feetX + 3, fy - 7, lid);
    putPx(dst, feetX + 4, fy - 7, lid);
    putPx(dst, feetX + 3, fy - 6, lid);
    putPx(dst, feetX + 4, fy - 6, lid);
  }
  holeClip = 0;
#else
  blitPlaceholder(dst, x, feetY, br.dir != DIR_L, dy);
  (void)mood;
#endif
}

static void effects(uint16_t* dst, int x, int y, Mood mood) {
  if (br.bph == 3) {
    float cyc = fmodf(br.t, 1.5f);
    if (cyc < 0.2f) {
      uint16_t eye = WORLD_PAL_DAY[W_PAPER];
      putPx(dst, WORLD_BURROW_X - 3, 90, eye);
      putPx(dst, WORLD_BURROW_X + 3, 90, eye);
    }
  }
  int shake = 0;
  if (br.act == ACT_REJECT && br.phase == PH_EVENT) shake = (int)(sinf(br.t * 26.f) * 2.f);
  if (br.act == ACT_REJECT) {
    putPx(dst, x + shake, y - 36, WORLD_PAL_DAY[W_PAPER]);
    putPx(dst, x + shake, y - 34, WORLD_PAL_DAY[W_PAPER]);
    putPx(dst, x + shake, y - 32, WORLD_PAL_DAY[W_OUTLINE]);
  }
  if (mood == MOOD_HAPPY && (br.act == ACT_HOP || br.act == ACT_HOPS || br.act == ACT_SPIN)) {
    uint16_t h = WORLD_PAL_DAY[W_RED];
    putPx(dst, x, y - 40, h);
    putPx(dst, x - 1, y - 39, h);
    putPx(dst, x + 1, y - 39, h);
    putPx(dst, x, y - 38, h);
  }
  if (br.act == ACT_NAP && br.trans == 0 && br.t > 0.3f) {
    int z = (int)(br.t * 10.f) % 8;
    putPx(dst, x + 12, y - 28 - z, WORLD_PAL_DAY[W_PAPER]);
    putPx(dst, x + 16, y - 34 - (z + 3) % 8, WORLD_PAL_DAY[W_PAPER]);
  }
  if (mood == MOOD_HUNGRY && (br.act == ACT_IDLE || br.act == ACT_FORAGE || br.act == ACT_EAT)) {
    int bx = x - 8, by = y - 42;
    for (int i = 0; i < 12; i++) putPx(dst, bx + i, by, WORLD_PAL_DAY[W_OUTLINE]);
    for (int i = 0; i < 12; i++) putPx(dst, bx + i, by + 7, WORLD_PAL_DAY[W_OUTLINE]);
    int w = (int)(sinf(br.t * 8.f) * 1.5f);
    putPx(dst, bx + 3 + w, by + 3, WORLD_PAL_DAY[W_RED]);
    putPx(dst, bx + 5 + w, by + 4, WORLD_PAL_DAY[W_RED]);
    putPx(dst, bx + 7 + w, by + 3, WORLD_PAL_DAY[W_GOLD]);
  }
  for (int i = 0; i < 8; i++) {
    if (motes[i].life <= 0.f) continue;
    putPx(dst, (int)motes[i].x, (int)motes[i].y, motes[i].col);
  }
  if (br.act == ACT_FED && br.t > 0.4f && br.t < 1.1f) {
    int n = (int)(br.t * 12.f) % 5;
    putPx(dst, x - 8 - n, y - n, WORLD_PAL_DAY[W_DIRT]);
    putPx(dst, x - 4, y - 2 - n, WORLD_PAL_DAY[W_DIRT_HI]);
  }
  if ((br.act == ACT_FED && br.phase == PH_EVENT) || (br.act == ACT_EAT && br.phase == PH_ACT)) {
    int wob = (int)(sinf(br.t * 10.f) * 1.5f);
    int wy = WORLD_BOWL_Y - 2;
    if (br.act == ACT_FED && br.t < 0.45f) wy = 60 + (int)(br.t * 100.f);
    putPx(dst, WORLD_BOWL_X + wob, wy, WORLD_PAL_DAY[W_RED]);
    putPx(dst, WORLD_BOWL_X + 1 + wob, wy + 1, WORLD_PAL_DAY[W_GOLD]);
    putPx(dst, WORLD_BOWL_X + 2 + wob, wy, WORLD_PAL_DAY[W_RED]);
  }
  if (br.act == ACT_HATCH && br.t < 1.5f) {
    int wob = (int)(sinf(br.t * 14.f) * 2.f);
    int ex = WORLD_BURROW_X + wob, ey = clampFeet(WORLD_BURROW_Y);
    for (int yy = -12; yy <= 0; yy++)
      for (int xx = -7; xx <= 7; xx++)
        if (xx * xx + yy * yy * 2 < 48) putPx(dst, ex + xx, ey + yy, WORLD_PAL_DAY[W_PAPER]);
    putPx(dst, ex - 7, ey - 4, WORLD_PAL_DAY[W_OUTLINE]);
    putPx(dst, ex + 7, ey - 4, WORLD_PAL_DAY[W_OUTLINE]);
    if (br.t > 0.7f) {
      putPx(dst, ex, ey - 8, WORLD_PAL_DAY[W_OUTLINE]);
      putPx(dst, ex + 1, ey - 5, WORLD_PAL_DAY[W_OUTLINE]);
      putPx(dst, ex - 1, ey - 4, WORLD_PAL_DAY[W_OUTLINE]);
    }
  }
  if ((br.phase == PH_DEAD || (br.act == ACT_DIE && br.t > 0.7f))) {
    putPx(dst, x - 3, y - 10, WORLD_PAL_DAY[W_OUTLINE]);
    putPx(dst, x - 1, y - 8, WORLD_PAL_DAY[W_OUTLINE]);
    putPx(dst, x - 1, y - 10, WORLD_PAL_DAY[W_OUTLINE]);
    putPx(dst, x - 3, y - 8, WORLD_PAL_DAY[W_OUTLINE]);
    putPx(dst, x + 4, y - 22, WORLD_PAL_DAY[W_PAPER]);
    putPx(dst, x + 6, y - 24, WORLD_PAL_DAY[W_PAPER]);
    putPx(dst, x + 2, y - 24, WORLD_PAL_DAY[W_PAPER]);
  }
  if (shooting && !deadWorld) {
    int head = shootX + (int)(shootT / 0.4f * 70.f);
    int hy = shootY + (int)(shootT / 0.4f * 18.f);
    for (int i = 0; i < 7; i++) putPx(dst, head - i, hy - i / 2, WORLD_PAL_NIGHT[W_STAR_T]);
  }
}

static void healthBar(uint16_t* dst, float hp) {
  if (hp < 0.f) hp = 0.f;
  if (hp > 100.f) hp = 100.f;
  uint16_t edge = WORLD_PAL_DAY[W_OUTLINE];
  uint16_t fill = hp > 60.f ? WORLD_PAL_DAY[W_GRASS_HI] : hp > 30.f ? WORLD_PAL_DAY[W_GOLD] : WORLD_PAL_DAY[W_RED];
  for (int x = 94; x <= 124; x++) {
    putPx(dst, x, 3, edge);
    putPx(dst, x, 7, edge);
  }
  for (int y = 3; y <= 7; y++) {
    putPx(dst, 94, y, edge);
    putPx(dst, 124, y, edge);
  }
  int n = (int)(hp * 28.f / 100.f);
  for (int x = 0; x < n; x++)
    for (int y = 4; y <= 6; y++) putPx(dst, 95 + x, y, fill);
}

static void copyBackground(uint16_t* dst) {
  for (int y = 0; y < 128; y++) {
    int base = (127 - y);
    const uint16_t* row = bg + y * 128;
    for (int x = 0; x < 128; x++) dst[base + x * 128] = row[x];
  }
}

void sceneDraw(uint16_t* canvas, const PetView& v, uint32_t now) {
  armNtp();
  static uint32_t last = 0;
  float dt = last ? (now - last) / 1000.f : 0.016f;
  last = now;
  if (dt < 0.f) dt = 0.f;
  if (dt > 0.05f) dt = 0.05f;

  Mood mood = shownMood(v);
  int tod = wantedTod();
  if (!deadWorld && !fading && tod != shownTod) {
    shownTod = tod;
    startFade(PAL_OF[tod], 2.f, 0);
  }

  if (fading) {
    fadeT += dt;
    float u = fadeT / fadeDur;
    if (u > 1.f) u = 1.f;
    int step = (int)(u * 8.f);
    for (int i = 0; i < WORLD_COLORS; i++) active[i] = lerp565(fadeFrom[i], fadeTo[i], (int)(u * 256.f));
    if (step != fadeStep) {
      fadeStep = step;
      cacheDirty = true;
    }
    if (u >= 1.f) {
      fading = false;
      copyPal(active, fadeTo);
      cacheDirty = true;
      if (fadeKind == 1) {
        deadWorld = true;
        br.fallReady = true;
        if (br.bph != 0) {
          br.fastExit = true;
          br.pendingOn = true;
          br.pendingAct = ACT_DIE;
          br.pendingScript = false;
          if (br.bph == 2 || br.bph == 3) burrowGoExit();
        } else if (br.phase != PH_EVENT) beginEvent(ACT_DIE);
      } else {
        deadWorld = false;
        shownTod = wantedTod();
      }
    }
  } else if (!deadWorld && tod == TOD_NIGHT) {
    if (now >= starFlipAt) {
      starDim = !starDim;
      starFlipAt = now + (uint32_t)rndi(400) + 300;
      copyPal(active, WORLD_PAL_NIGHT);
      applyStarWater();
      cacheDirty = true;
    }
    if (now >= waterFlipAt) {
      waterHi = !waterHi;
      waterFlipAt = now + 600;
      copyPal(active, WORLD_PAL_NIGHT);
      applyStarWater();
      cacheDirty = true;
    }
    nextShoot -= dt;
    if (!shooting && nextShoot <= 0.f) {
      shooting = true;
      shootT = 0.f;
      shootX = rndi(40) + 4;
      shootY = rndi(24) + 8;
      nextShoot = rndf(20.f, 40.f);
    }
  } else if (!deadWorld && now >= waterFlipAt) {
    waterHi = !waterHi;
    waterFlipAt = now + 600;
    copyPal(active, PAL_OF[tod]);
    applyStarWater();
    cacheDirty = true;
  }
  if (shooting) {
    shootT += dt;
    if (shootT > 0.4f) shooting = false;
  }

  if (v.anim != ANIM_NONE && v.animStarted && v.animStarted != br.seenEvent && br.phase != PH_DEAD) {
    br.seenEvent = v.animStarted;
    if (v.anim == ANIM_FED) beginEvent(ACT_FED);
    else if (v.anim == ANIM_REJECTED) beginEvent(ACT_REJECT);
    else if (v.anim == ANIM_DIED) {
      br.deadLatched = false;
      br.fallReady = false;
      startFade(WORLD_PAL_DEAD, 1.5f, 1);
    } else if (v.anim == ANIM_HATCHED) {
      startFade(PAL_OF[wantedTod()], 2.f, 2);
      beginEvent(ACT_HATCH);
    }
  }
  if (br.greet && br.phase != PH_EVENT && br.phase != PH_DEAD && br.phase != PH_FADE) {
    br.greet = false;
    if (br.bph == 1) br.bph = 0;
    if (br.bph != 0) {
      br.pendingOn = true;
      br.pendingAct = ACT_WAVE;
      br.pendingScript = true;
      br.fastExit = true;
      if (br.bph == 2 || br.bph == 3) burrowGoExit();
    } else {
      emerge();
      beginAct(ACT_WAVE, mood);
      soundPlay(CUE_CHIRP);
      Serial.println("[anim] play wave");
    }
  }

  if (mood == MOOD_DEAD && !deadWorld && !fading && br.phase != PH_EVENT && !br.deadLatched) {
    br.deadLatched = true;
    snapPal(WORLD_PAL_DEAD, true);
    br.phase = PH_DEAD;
  } else if (mood != MOOD_DEAD && (br.phase == PH_DEAD || deadWorld) && !fading &&
             br.act != ACT_HATCH) {
    br.deadLatched = false;
    startFade(PAL_OF[wantedTod()], 2.f, 2);
    br.phase = PH_ACT;
    br.act = ACT_IDLE;
    br.rout = ROUT_NONE;
    br.trans = 0;
  }

  bool holdForDeathFade = fading && fadeKind == 1;
  if (holdForDeathFade && br.bph == 1) br.bph = 0;
  if (holdForDeathFade && br.bph != 0) {
    br.fastExit = true;
    if (!br.pendingOn) {
      br.pendingOn = true;
      br.pendingAct = ACT_DIE;
      br.pendingScript = false;
    }
    if (br.bph == 2 || br.bph == 3) burrowGoExit();
  }
  if (br.bph != 0) {
    tickBurrow(mood, dt);
  } else if (holdForDeathFade) {
    if (br.act == ACT_OFFSCREEN) emerge();
    br.phase = PH_ACT;
    br.act = ACT_IDLE;
    br.rout = ROUT_NONE;
    br.trans = 0;
  } else if (br.rout == ROUT_NONE && !br.scripted && br.phase == PH_ACT && mood != MOOD_DEAD &&
             !deadWorld) {
    startGap(mood);
  } else if (br.phase == PH_EVENT) {
    br.t += dt;
    if (br.act == ACT_FED) {
      if (!walkWatch(MOOD_HAPPY, dt)) stepToward(MOOD_HAPPY, dt);
      if (br.phase == PH_EVENT && br.t > 1.55f) startRoutine(mood);
    } else if (br.act == ACT_REJECT) {
      if (br.t > 0.8f) startRoutine(mood);
    } else if (br.act == ACT_DIE) {
      if (br.t > 1.35f) {
        br.phase = PH_DEAD;
        br.deadLatched = true;
      }
    } else if (br.act == ACT_HATCH) {
      if (br.t > 2.05f) {
        if (br.moodLock == (int)MOOD_DEAD) br.moodLock = MOOD_HAPPY;
        br.deadLatched = false;
        br.phase = PH_ACT;
        br.rout = ROUT_NONE;
        if (!deadWorld) startRoutine(mood);
      }
    }
  } else if (br.trans) {
    br.t += dt;
    if (br.t >= br.dur) {
      if (br.trans == 1) {
        br.trans = 0;
        br.act = br.seat;
        br.t = 0;
        br.exitHold = false;
        br.phase = PH_ACT;
        pickSitPose(br.seat);
        br.dur = rollDur(br.seat, false);
        Serial.printf("[act] %s\n", ACT_NAME[br.seat]);
      } else {
        br.trans = 0;
        if (br.scripted) {
          br.scripted = false;
          startRoutine(mood);
        } else {
          beginStep(mood);
        }
      }
    }
  } else if (br.phase == PH_GOTO && br.act == ACT_OFFSCREEN) {
    br.t += dt;
    stepToward(mood, dt);  // no walkWatch — offscreen must not be aborted
    if (br.sub == 0) {
      // Keep running until the sprite is fully past the edge, then hide.
      if (kiwiFullyOffscreen()) {
        br.phase = PH_ACT;
        br.sub = 1;
        br.t = 0;
        br.dur = rndf(1.f, 2.f);
        Serial.println("offscreen: hidden");
      }
    } else if (nearTarget()) {
      finishCurrent(mood);
    }
  } else if (br.phase == PH_GOTO) {
    br.t += dt;
    bool stuck = !br.exitHold && walkWatch(mood, dt);
    if (!stuck && !br.exitHold) stepToward(mood, dt);
    if (!stuck && nearTarget()) br.exitHold = true;
    if (br.exitHold && atLoopEnd(br.t, dt, loopLen(ACT_WALK))) {
      br.exitHold = false;
      br.t = 0;
      if (br.act == ACT_WALK) finishCurrent(mood);
      else if (seated(br.act)) {
        br.seat = br.act;
        br.trans = 1;
        br.phase = PH_ACT;
        br.dur = 0.26f;
        Serial.println("[act] sit-down");
      } else {
        br.phase = PH_ACT;
        if (br.act == ACT_BURROW) {
          br.sub = 0;
          br.dir = DIR_U;
          br.dur = 0.8f;
        } else if (br.act == ACT_FORAGE || br.act == ACT_EAT || br.act == ACT_DRINK ||
                   br.act == ACT_DIG) {
          beginGroundFeed(br.act);
        } else {
          br.dur = rollDur(br.act, br.rout == ROUT_GAP);
        }
        Serial.printf("[act] %s\n", ACT_NAME[br.act]);
      }
    }
  } else if (br.phase == PH_ACT && br.act == ACT_OFFSCREEN) {
    br.t += dt;
    if (br.sub == 1 && br.t >= br.dur) {
      if (rndi(4) == 0) br.side = (int8_t)(-br.side);
      // Start just outside the edge and walk in to a normal in-bounds spot.
      br.x = offscreenExitX(br.side);
      br.y = clampFeet(br.y);
      br.tx = clampWalkX(br.side < 0 ? 40.f : 96.f);
      br.ty = clampFeet(br.y);
      br.phase = PH_GOTO;
      br.sub = 2;
      br.t = 0;
      br.markX = br.x;
      br.markY = br.y;
      br.stillFor = 0;
      br.walkedFor = 0;
      faceTarget();
      Serial.printf("offscreen: return %c\n", br.side < 0 ? 'L' : 'R');
    }
  } else if (br.phase == PH_ACT &&
             (br.act == ACT_FORAGE || br.act == ACT_EAT || br.act == ACT_DRINK || br.act == ACT_DIG)) {
    tickGround(mood, dt);
  } else if (br.phase == PH_ACT) {
    br.t += dt;
    if (!br.exitHold && br.t >= br.dur) br.exitHold = true;
    if (br.exitHold && atLoopEnd(br.t, dt, loopLen(br.act))) finishCurrent(mood);
  }
  stepMotes(dt);

  if (cacheDirty) rebuildCache();
  copyBackground(canvas);

  int dy = 0;
  if (br.act == ACT_HOP || br.act == ACT_HOPS || br.act == ACT_WAVE ||
      (br.act == ACT_FED && br.t > 1.1f) || (br.act == ACT_HATCH && br.t > 1.45f) ||
      br.act == ACT_SPIN) {
    float local = br.t;
    if (br.act == ACT_HOPS) local = br.t - floorf(br.t / 0.35f) * 0.35f;
    else if (br.act == ACT_FED) local = br.t - 1.1f;
    else if (br.act == ACT_HATCH) local = br.t - 1.45f;
    else if (br.act == ACT_WAVE) local = br.t > 0.15f ? br.t - 0.15f : 0.f;
    else if (br.act == ACT_SPIN) local = ((int)(br.t / 0.08f) & 1) ? 0.12f : 0.02f;
    dy = (int)hopDy(local);
  } else if (br.act == ACT_DIE && br.t > 0.55f && br.t < 1.15f) {
    dy = ((int)(br.t * 8.f) & 1) ? -1 : 0;
  } else if (br.trans == 1) {
    dy = 1;
  } else if (br.trans == 2) {
    dy = (int)standHop(br.t);
  } else if (seated(br.act) && br.phase == PH_ACT && fmodf(br.t, 1.5f) < 0.28f) {
    dy = 1;
  }

  bool tucked = br.bph == 3 || (br.act == ACT_OFFSCREEN && br.phase == PH_ACT && br.sub == 1);
  if (!tucked && !(br.act == ACT_HATCH && br.t < 1.45f) && br.phase != PH_FADE)
    drawActor(canvas, (int)br.x, (int)br.y, dy, mood);
  else if (!tucked && br.phase == PH_FADE)
    drawActor(canvas, (int)br.x, (int)br.y, 0, mood);
  effects(canvas, (int)br.x, (int)br.y, mood);
  healthBar(canvas, v.s.haveServer ? v.healthShown : 0.f);
}
