#include "display.h"

#include <SPI.h>
#include <WiFi.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1351.h>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <ctime>

#include "button.h"
#include "config.h"
#include "scene.h"
#include "net.h"
#include "serial_gate.h"
#include "state.h"

static Adafruit_SSD1351 oled(SCREEN_W, SCREEN_H, &SPI, PIN_CS, PIN_DC, PIN_RST);
static GFXcanvas16 canvas(SCREEN_W, SCREEN_H);

static const uint16_t DIM = rgb565(180, 190, 210);
static const uint16_t HINT = rgb565(110, 110, 130);

// KIWIFRM2 mirror. Off by default. At most one in-flight TX buffer frame.
static bool mirrorOn = false;
static uint32_t mirrorLastMs = 0;
static uint32_t mirrorFrameId = 0;
static uint32_t mirrorMinIntervalMs = FRAME_MS;
static int mirrorTxCap = 0;  // measured free size of empty TX ring

static constexpr size_t MIRROR_TX_BUF = 16384;
static constexpr size_t MIRROR_HDR = 25;  // magic+w+h+fmt+len+crc+id
static constexpr size_t MIRROR_RAW = (size_t)SCREEN_W * (size_t)SCREEN_H * 2u;
static constexpr size_t MIRROR_RLE_CAP = (size_t)SCREEN_W * (size_t)SCREEN_H * 3u;
static uint8_t mirrorBuf[MIRROR_HDR + MIRROR_RLE_CAP];

void displayMirrorNoteFps(float fps) {
  // Prefer 30 fps; if drawing dips below 28, ease the stream to 15 fps.
  mirrorMinIntervalMs = (fps > 0.f && fps < 28.f) ? 66u : (uint32_t)FRAME_MS;
}

static size_t encodeRle(const uint16_t* px, size_t count, uint8_t* out, size_t outMax) {
  size_t o = 0;
  size_t i = 0;
  while (i < count) {
    uint16_t color = px[i];
    size_t run = 1;
    while (i + run < count && px[i + run] == color && run < 255) run++;
    if (o + 3 > outMax) return 0;  // overflow → caller falls back to raw
    out[o++] = (uint8_t)run;
    out[o++] = (uint8_t)(color & 0xFF);
    out[o++] = (uint8_t)(color >> 8);
    i += run;
  }
  return o;
}

static void streamFrame() {
  if (!mirrorOn) return;
  uint32_t now = millis();
  if (mirrorLastMs != 0 && (now - mirrorLastMs) < mirrorMinIntervalMs) return;

  // Previous frame still draining through the TX ring — skip, never queue.
  if (mirrorTxCap <= 0) mirrorTxCap = serialHwAvailableForWrite();
  if (mirrorTxCap > 0 && serialHwAvailableForWrite() < mirrorTxCap) return;

  const uint16_t* pixels = canvas.getBuffer();
  const size_t nPx = (size_t)SCREEN_W * (size_t)SCREEN_H;

  uint8_t fmt = 1;
  size_t payload = encodeRle(pixels, nPx, mirrorBuf + MIRROR_HDR, MIRROR_RLE_CAP);
  if (payload == 0) {
    fmt = 0;
    payload = MIRROR_RAW;
    memcpy(mirrorBuf + MIRROR_HDR, pixels, MIRROR_RAW);
  }

  const uint16_t w = SCREEN_W;
  const uint16_t h = SCREEN_H;
  const uint32_t payload32 = (uint32_t)payload;
  const uint32_t crc = kiwiCrc32(mirrorBuf + MIRROR_HDR, payload);
  const uint32_t id = mirrorFrameId + 1;

  memcpy(mirrorBuf, "KIWIFRM2", 8);
  memcpy(mirrorBuf + 8, &w, 2);
  memcpy(mirrorBuf + 10, &h, 2);
  mirrorBuf[12] = fmt;
  memcpy(mirrorBuf + 13, &payload32, 4);
  memcpy(mirrorBuf + 17, &crc, 4);
  memcpy(mirrorBuf + 21, &id, 4);

  const size_t total = MIRROR_HDR + payload;
  size_t n = serialHwWrite(mirrorBuf, total);
  if (n == total) {
    mirrorFrameId = id;
    mirrorLastMs = now;
  }
}

bool displayMirrorCommand(char c) {
  if (c == 'v') {
    Serial.println("[mirror] on");
    serialSetMirrorMute(true);
    mirrorOn = true;
    mirrorLastMs = 0;
    netSetSerialQuiet(true);
    return true;
  }
  if (c == 'x') {
    mirrorOn = false;
    serialSetMirrorMute(false);
    netSetSerialQuiet(false);
    Serial.println("[mirror] off");
    return true;
  }
  return false;
}

static void present() {
  oled.drawRGBBitmap(0, 0, canvas.getBuffer(), SCREEN_W, SCREEN_H);
  streamFrame();
}

void sanitizeForDisplay(char* dst, size_t n, const char* src) {
  if (!dst || n == 0) return;
  if (!src) src = "";
  size_t o = 0;
  const unsigned char* p = (const unsigned char*)src;
  while (*p && o + 1 < n) {
    unsigned char c = *p;
    if (c < 0x80) {
      dst[o++] = (c == '`') ? '\'' : (char)c;
      p++;
      continue;
    }
    uint32_t cp = 0;
    int need = 0;
    if ((c & 0xE0) == 0xC0) {
      cp = c & 0x1F;
      need = 1;
    } else if ((c & 0xF0) == 0xE0) {
      cp = c & 0x0F;
      need = 2;
    } else if ((c & 0xF8) == 0xF0) {
      cp = c & 0x07;
      need = 3;
    } else {
      dst[o++] = '?';
      p++;
      continue;
    }
    bool ok = cp >= (need == 1 ? 0x80u : need == 2 ? 0x800u : 0x10000u);
    for (int i = 0; ok && i < need; i++) {
      unsigned char cont = p[1 + i];
      if ((cont & 0xC0) != 0x80) ok = false;
      else cp = (cp << 6) | (cont & 0x3F);
    }
    if (!ok) {
      dst[o++] = '?';
      p++;
      continue;
    }
    p += 1 + need;
    const char* rep = nullptr;
    if (cp == 0x2019 || cp == 0x2018 || cp == 0x0060) rep = "'";
    else if (cp == 0x201C || cp == 0x201D) rep = "\"";
    else if (cp == 0x2013 || cp == 0x2014) rep = "-";
    else if (cp == 0x2026) rep = "...";
    else rep = "?";
    for (const char* r = rep; *r && o + 1 < n; r++) dst[o++] = *r;
  }
  dst[o] = 0;
}

void formatDeadline(char* dst, size_t n, time_t due) {
  if (!dst || n == 0) return;
  time_t now = time(nullptr);
  if (due <= 0 || now < 1700000000) {
    snprintf(dst, n, "syncing time");
    return;
  }
  long diff = (long)(due - now);
  if (diff > 0 && diff < 12L * 3600L) {
    int h = (int)(diff / 3600);
    int m = (int)((diff % 3600) / 60);
    if (h > 0 && m > 0) snprintf(dst, n, "in %dh %dm", h, m);
    else if (h > 0) snprintf(dst, n, "in %dh", h);
    else snprintf(dst, n, "in %dm", m);
    return;
  }
  struct tm dueTm;
  struct tm nowTm;
  localtime_r(&due, &dueTm);
  localtime_r(&now, &nowTm);
  int dayDiff = (dueTm.tm_yday + dueTm.tm_year * 366) - (nowTm.tm_yday + nowTm.tm_year * 366);
  int hour = dueTm.tm_hour;
  int h12 = hour % 12;
  if (h12 == 0) h12 = 12;
  char clock[16];
  snprintf(clock, sizeof clock, "%d:%02d %s", h12, dueTm.tm_min, hour >= 12 ? "PM" : "AM");
  if (dayDiff == 0) snprintf(dst, n, "today %s", clock);
  else if (dayDiff == 1) snprintf(dst, n, "tomorrow %s", clock);
  else if (dayDiff > 1) snprintf(dst, n, "in %d days", dayDiff);
  else if (dayDiff == -1) snprintf(dst, n, "yesterday %s", clock);
  else snprintf(dst, n, "%d days ago", -dayDiff);
}

static void centerText(const char* s, int y, uint8_t size, uint16_t col) {
  int16_t x1, y1;
  uint16_t w, h;
  canvas.setTextSize(size);
  canvas.setTextWrap(false);
  canvas.getTextBounds(s, 0, y, &x1, &y1, &w, &h);
  canvas.setCursor((SCREEN_W - (int)w) / 2, y);
  canvas.setTextColor(col);
  canvas.print(s);
}

static void textAt(int x, int y, const char* s, uint16_t col, uint8_t size = 1) {
  canvas.setTextSize(size);
  canvas.setTextWrap(false);
  canvas.setTextColor(col);
  canvas.setCursor(x, y);
  canvas.print(s);
}

static void textRight(int right, int y, const char* s, uint16_t col) {
  int16_t x1, y1;
  uint16_t w, h;
  canvas.setTextSize(1);
  canvas.setTextWrap(false);
  canvas.getTextBounds(s, 0, y, &x1, &y1, &w, &h);
  canvas.setCursor(right - (int)w, y);
  canvas.setTextColor(col);
  canvas.print(s);
}

static void caption(const char* s, int y, uint16_t col, uint32_t now) {
  if (!s || !s[0]) return;
  canvas.setTextSize(1);
  canvas.setTextWrap(false);
  int16_t x1, y1;
  uint16_t w, h;
  canvas.getTextBounds(s, 0, y, &x1, &y1, &w, &h);
  canvas.setTextColor(col);
  if (w <= SCREEN_W - 8) {
    canvas.setCursor((SCREEN_W - (int)w) / 2, y);
    canvas.print(s);
    return;
  }
  int span = (int)w + 24;
  int hold = 36;
  int tick = (int)((now / 40) % (uint32_t)(span + hold));
  int off = tick < hold ? 0 : tick - hold;
  canvas.setCursor(4 - off, y);
  canvas.print(s);
  canvas.setCursor(4 - off + span, y);
  canvas.print(s);
}

static void drawHoldOverlay() {
  if (!buttonDown() || buttonHeldMs() < HOLD_HINT_MS) return;
  uint32_t held = buttonHeldMs();
  canvas.fillRect(0, 108, SCREEN_W, 20, C_BLACK);
  if (!buttonPairLatched()) {
    int w = (int)((held - HOLD_HINT_MS) * SCREEN_W / (LONG_PRESS_MS - HOLD_HINT_MS));
    if (w > SCREEN_W) w = SCREEN_W;
    if (w < 0) w = 0;
    centerText("hold to pair", 110, 1, C_WHITE);
    canvas.fillRect(0, 122, w, 6, rgb565(120, 220, 255));
  } else {
    uint32_t span = RESET_HOLD_MS - LONG_PRESS_MS;
    int w = (int)((held - LONG_PRESS_MS) * SCREEN_W / span);
    if (w > SCREEN_W) w = SCREEN_W;
    if (w < 0) w = 0;
    centerText("hold to reset", 110, 1, rgb565(255, 190, 160));
    canvas.fillRect(0, 122, w, 6, rgb565(240, 80, 70));
  }
}

static void drawCloudSlash(int x, int y) {
  uint16_t c = rgb565(200, 208, 220);
  uint16_t slash = rgb565(240, 80, 80);
  canvas.fillCircle(x + 2, y + 4, 2, c);
  canvas.fillCircle(x + 6, y + 3, 3, c);
  canvas.fillRect(x + 1, y + 5, 8, 3, c);
  canvas.drawLine(x, y + 9, x + 10, y, slash);
  canvas.drawLine(x + 1, y + 9, x + 11, y, slash);
}

static void formatAgo(char* dst, size_t n, uint32_t at, uint32_t now) {
  if (at == 0) {
    snprintf(dst, n, "never");
    return;
  }
  uint32_t s = (now - at) / 1000;
  if (s < 60) snprintf(dst, n, "%lus ago", (unsigned long)s);
  else if (s < 3600) snprintf(dst, n, "%lum ago", (unsigned long)(s / 60));
  else snprintf(dst, n, "%luh ago", (unsigned long)(s / 3600));
}

static void formatClock(char* dst, size_t n, int sec) {
  if (sec < 0) sec = 0;
  if (sec > 99 * 3600) sec = 99 * 3600;
  int h = sec / 3600;
  int m = (sec % 3600) / 60;
  int s = sec % 60;
  snprintf(dst, n, "%d:%02d:%02d", h, m, s);
}

static void drawPet(const PetView& v, uint32_t now, bool) {
  sceneDraw(canvas.getBuffer(), v, now);
}

static void drawToday(const PetView& v) {
  canvas.fillScreen(rgb565(12, 14, 24));
  centerText("TODAY", 6, 2, C_WHITE);

  char buf[32];
  if (!v.s.haveServer) {
    textAt(6, 34, "syncing...", DIM);
    return;
  }

  snprintf(buf, sizeof buf, "%d / %d min", v.s.minutesToday, v.s.goalMinutes);
  textAt(6, 32, buf, C_WHITE);
  float frac = 0;
  if (v.s.goalMinutes > 0) frac = (float)v.s.minutesToday / (float)v.s.goalMinutes;
  if (frac < 0) frac = 0;
  if (frac > 1) frac = 1;
  canvas.drawRect(6, 46, 116, 8, C_WHITE);
  int fill = (int)(114 * frac);
  uint16_t bar = frac >= 1.f ? rgb565(80, 220, 120) : rgb565(140, 170, 255);
  if (fill > 0) canvas.fillRect(7, 47, fill, 6, bar);

  formatClock(buf, sizeof buf, v.daySecondsShown);
  textAt(6, 64, "Ends in", DIM);
  textAt(58, 64, buf, C_WHITE);

  snprintf(buf, sizeof buf, "%d %s", v.s.streak, v.s.streak == 1 ? "day" : "days");
  textAt(6, 80, "Streak", DIM);
  textAt(58, 80, buf, C_WHITE);

  if (v.s.crunch) {
    canvas.fillRoundRect(6, 98, 52, 14, 3, rgb565(240, 100, 50));
    textAt(12, 101, "CRUNCH", C_BLACK);
  }
}

static void drawNext(const PetView& v, uint32_t now) {
  canvas.fillScreen(rgb565(16, 12, 22));
  centerText("NEXT UP", 6, 2, C_WHITE);
  if (!v.s.haveServer) {
    textAt(6, 40, "syncing...", DIM);
    return;
  }
  if (!v.s.nextPresent) {
    textAt(6, 40, "Nothing coming up", DIM);
    return;
  }

  const char* kind = v.s.nextKind;
  const char* label = "EVENT";
  uint16_t kindCol = rgb565(120, 170, 255);
  char other[24];
  if (strcasecmp(kind, "exam") == 0) {
    label = "EXAM";
    kindCol = rgb565(230, 70, 70);
  } else if (strcasecmp(kind, "assignment") == 0 || strcasecmp(kind, "due") == 0) {
    label = "DUE";
    kindCol = rgb565(230, 190, 70);
  } else if (strcasecmp(kind, "other") == 0 || strcasecmp(kind, "class") == 0 ||
             strcasecmp(kind, "event") == 0) {
    label = "CLASS/EVENT";
  } else if (kind[0]) {
    sanitizeForDisplay(other, sizeof other, kind);
    for (char* p = other; *p; ++p)
      if (*p >= 'a' && *p <= 'z') *p = (char)(*p - 'a' + 'A');
    label = other;
    kindCol = C_WHITE;
  }
  textAt(6, 32, label, kindCol);

  char title[96];
  sanitizeForDisplay(title, sizeof title, v.s.nextTitle);
  caption(title[0] ? title : "Untitled", 50, C_WHITE, now);

  char when[40];
  formatDeadline(when, sizeof when, v.s.nextDue);
  textAt(6, 78, when, C_WHITE);
}

static void drawSystem(const PetView& v, uint32_t now) {
  canvas.fillScreen(rgb565(10, 20, 30));
  centerText("SYSTEM", 6, 2, C_WHITE);

  char value[40];
  bool up = netWifiUp();
  char ssid[96];
  sanitizeForDisplay(ssid, sizeof ssid, up ? WiFi.SSID().c_str() : "down");
  uint16_t col = up ? rgb565(80, 220, 120) : rgb565(240, 200, 60);
  int16_t x1, y1;
  uint16_t tw, th;
  canvas.setTextSize(1);
  canvas.setTextWrap(false);
  canvas.getTextBounds(ssid, 0, 32, &x1, &y1, &tw, &th);
  if (tw > SCREEN_W) {
    caption(ssid, 32, col, now);
  } else {
    textAt(6, 32, "Wi-Fi", DIM);
    textAt(52, 32, ssid, col);
  }

  if (up) snprintf(value, sizeof value, "%d dBm", WiFi.RSSI());
  else snprintf(value, sizeof value, "--");
  textAt(6, 46, "Signal", DIM);
  textAt(52, 46, value, C_WHITE);

  formatAgo(value, sizeof value, v.s.lastSyncAt, now);
  textAt(6, 60, "Sync", DIM);
  textAt(52, 60, value, C_WHITE);

  textAt(6, 74, "FW", DIM);
  textAt(52, 74, FW_VERSION, C_WHITE);

  snprintf(value, sizeof value, "%u", (unsigned)ESP.getFreeHeap());
  textAt(6, 88, "Heap", DIM);
  textAt(52, 88, value, C_WHITE);
}

static void drawNotice(const char* raw, int y) {
  char buf[160];
  sanitizeForDisplay(buf, sizeof buf, raw);
  const char* s = buf;
  if (!s[0]) return;
  uint16_t col = rgb565(255, 170, 120);
  if (strlen(s) <= 21) {
    centerText(s, y, 1, col);
    return;
  }
  int split = 21;
  while (split > 8 && s[split] != ' ') split--;
  if (s[split] != ' ') split = 21;
  char a[22], b[22];
  snprintf(a, sizeof a, "%.*s", split, s);
  const char* rest = s + split;
  if (*rest == ' ') rest++;
  snprintf(b, sizeof b, "%.21s", rest);
  centerText(a, y, 1, col);
  centerText(b, y + 12, 1, col);
}

static void drawBoot() {
  canvas.fillScreen(C_BLACK);
  centerText("KIWI", 40, 3, rgb565(140, 220, 120));
  centerText("booting...", 72, 1, C_WHITE);
}

static void drawPair(const PetView& v, uint32_t now) {
  canvas.fillScreen(rgb565(8, 8, 20));
  int pulse = 120 + (int)(100 * sin(now / 200.0));
  if (pulse < 0) pulse = 0;
  if (pulse > 255) pulse = 255;
  canvas.drawRoundRect(2, 2, 124, 124, 8, rgb565((uint8_t)pulse, (uint8_t)(pulse / 2), 255));
  centerText("PAIR", 12, 1, C_WHITE);

  const char* code = v.s.pairCode[0] ? v.s.pairCode : "------";
  uint8_t size = strlen(code) <= 6 ? 3 : 2;
  centerText(code, 36, size, rgb565(120, 220, 255));
  centerText("Enter this code on", 78, 1, DIM);
  centerText("the Kiwi site", 90, 1, DIM);
  if (v.notice[0]) drawNotice(v.notice, 104);
  else if (v.s.paired) centerText("press to exit", 110, 1, HINT);
}

static void drawPortal() {
  canvas.fillScreen(rgb565(10, 20, 30));
  centerText("Connect your phone", 28, 1, C_WHITE);
  centerText("to Wi-Fi:", 42, 1, C_WHITE);
  centerText(WIFI_AP_NAME, 62, 2, rgb565(120, 220, 255));
  centerText("hold 10s to reset", 110, 1, HINT);
}

static void drawConnecting(const PetView& v) {
  canvas.fillScreen(rgb565(10, 20, 30));
  centerText("Connecting Wi-Fi", 48, 1, C_WHITE);
  drawNotice(v.notice, 78);
  centerText("hold 10s to reset", 110, 1, HINT);
}

static void drawRegistering(const PetView& v) {
  canvas.fillScreen(rgb565(10, 20, 30));
  centerText("Registering", 44, 1, C_WHITE);
  drawNotice(v.notice, 72);
}

void displayBegin() {
  SPI.begin(PIN_SCK, -1, PIN_MOSI, PIN_CS);
  oled.begin(16000000);
  sceneBegin();
  // 90 degrees clockwise. The panel stays at rotation 0 and receives the
  // already-rotated canvas, so every frame turns together.
  canvas.setRotation(1);
  oled.fillScreen(C_BLACK);
  drawBoot();
  present();
  Serial.println("[screen] KIWI booting...");
}

void displayMessage(const char* title, const char* line) {
  canvas.fillScreen(C_BLACK);
  centerText(title, 44, 2, C_WHITE);
  centerText(line, 74, 1, DIM);
  present();
}

void displayRender(uint32_t now) {
  PetView v = stateView();
  NetPhase phase = netPhase();
  bool live = phase == NET_READY;
  bool pairing = live && (!v.s.paired || v.showPairing);

  if (phase == NET_BOOT) drawBoot();
  else if (phase == NET_PORTAL) drawPortal();
  else if (phase == NET_WIFI) drawConnecting(v);
  else if (phase == NET_REGISTER) drawRegistering(v);
  else if (pairing) drawPair(v, now);
  else if (v.screen == SCR_TODAY) drawToday(v);
  else if (v.screen == SCR_NEXT) drawNext(v, now);
  else if (v.screen == SCR_SYSTEM) drawSystem(v, now);
  else drawPet(v, now, !v.online);

  if (live && !pairing && !v.online && v.screen != SCR_PET) drawCloudSlash(114, 22);
  if (live && pairing && !v.online) drawCloudSlash(108, 8);

  bool hidePairBar = phase == NET_PORTAL || phase == NET_WIFI || phase == NET_REGISTER || pairing;
  if (!hidePairBar || buttonPairLatched()) drawHoldOverlay();
  present();
}
