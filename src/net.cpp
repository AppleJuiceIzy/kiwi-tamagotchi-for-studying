#include "net.h"

#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <WiFiManager.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <esp_wifi.h>
#include <cstring>
#include <cstdio>
#include <ctime>

#include "config.h"
#include "display.h"
#include "freertos/semphr.h"
#include "state.h"

// -----------------------------------------------------------------------------
// Kiwi device API. API_BASE has no trailing slash.
//
// POST {API_BASE}/device-register
//   {"device_id":"<12 uppercase hex, WiFi MAC, no colons>","fw":"0.1.0"}
//   200 {"device_token":"kiwi_...","pair_code":"ACPJZX","paired":false}
//   The token is saved in NVS and sent as: Authorization: Bearer <token>
//   Later boots reuse the token. Register again only when it is missing or
//   device-state returns 401.
//
// GET {API_BASE}/device-state
//   200 {
//     "paired": true,
//     "pair_code": "AB12CD",
//     "mood": "happy",              // happy | hungry | sick | dead
//     "health": 82.5,               // 0..100, snapped on each poll
//     "decay_per_sec": 0.02,        // subtracted on-device between polls
//     "minutes_today": 45,
//     "goal_minutes": 120,
//     "day_seconds_left": 14400,
//     "streak": 3,
//     "crunch": false,
//     "next_deadline": {"title": "...", "kind": "exam|assignment|other", "due_at": "...Z"},
//     "kiwi_line": "locked in :)",
//     "last_event": {"id": "18", "type": "fed"}
//   }
//   last_event.type is fed | rejected | died | hatched.
//   The animation plays once each time id changes. The id is stored in NVS
//   so a reboot does not replay it.
//
// Success polls every 5 s. Transport errors, HTTP errors, and bad JSON keep
// the last snapshot, raise the cloud-slash icon, and retry in 30 s.
// 401 forgets the token and registers again.
// -----------------------------------------------------------------------------

static WiFiManager wm;
static SemaphoreHandle_t nvsMu = nullptr;
static TaskHandle_t netHandle = nullptr;

static char token[256];
static char seenEvent[64];
static PetSnapshot shadow;
static volatile bool portalUp = false;
static volatile bool wantPortal = false;
static volatile bool hasToken = false;
static volatile bool radioStarted = false;
static bool hasJoined = false;
static bool wifiWasUp = false;

static void nvsLock() { xSemaphoreTake(nvsMu, portMAX_DELAY); }
static void nvsUnlock() { xSemaphoreGive(nvsMu); }

static void applyTxPower() { WiFi.setTxPower(WIFI_POWER_8_5dBm); }

static void onWifiEvent(WiFiEvent_t event, WiFiEventInfo_t) {
  // Super Mini antenna fix: TX power must be set after WiFi.begin, which
  // starts the STA interface. WiFiManager calls begin itself on portal save.
  if (event == ARDUINO_EVENT_WIFI_STA_START || event == ARDUINO_EVENT_WIFI_STA_CONNECTED) {
    applyTxPower();
  }
  if (event == ARDUINO_EVENT_WIFI_STA_START) {
    Serial.println("[wifi] tx power 8.5 dBm");
  }
}

static bool staCredentialsSaved() {
  wifi_config_t conf;
  memset(&conf, 0, sizeof conf);
  esp_err_t err = esp_wifi_get_config(WIFI_IF_STA, &conf);
  if (err != ESP_OK) {
    Serial.printf("[wifi] get_config failed (%d)\n", (int)err);
    return false;
  }
  return conf.sta.ssid[0] != 0;
}

// Server requires exactly 12 uppercase hex chars, no colons.
// WiFi.macAddress() is the source of truth ("A1:B2:C3:D4:E5:F6" -> "A1B2C3D4E5F6").
static bool deviceId(char out[13]) {
  String mac = WiFi.macAddress();
  size_t n = 0;
  for (size_t i = 0; i < mac.length() && n < 12; i++) {
    char c = mac[i];
    if (c == ':') continue;
    if (c >= 'a' && c <= 'f') c = (char)(c - 'a' + 'A');
    out[n++] = c;
  }
  out[n] = 0;
  if (n != 12) return false;
  for (size_t i = 0; i < 12; i++) {
    char c = out[i];
    if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) return false;
  }
  return true;
}

static void loadNvs() {
  nvsLock();
  Preferences prefs;
  // Read-write so the namespace is created on a blank chip. Read-only
  // fails with NOT_FOUND the first time and looks like a crash.
  if (!prefs.begin(NVS_NS, false)) {
    nvsUnlock();
    Serial.println("[nvs] open failed");
    return;
  }
  if (prefs.isKey("token")) prefs.getString("token", token, sizeof token);
  if (prefs.isKey("pair")) prefs.getString("pair", shadow.pairCode, sizeof shadow.pairCode);
  if (prefs.isKey("eid")) prefs.getString("eid", seenEvent, sizeof seenEvent);
  if (prefs.isKey("paired")) shadow.paired = prefs.getBool("paired", false);
  prefs.end();
  nvsUnlock();

  if (!token[0]) shadow.paired = false;
  hasToken = token[0] != 0;
  shadow.linkKnown = hasToken && (shadow.paired || shadow.pairCode[0]);
  if (token[0]) {
    Serial.printf("TOKEN: %s\n", token);
    Serial.printf("[nvs] token saved, paired=%d code=%s\n", shadow.paired ? 1 : 0, shadow.pairCode);
  } else {
    Serial.println("[nvs] no device token");
  }
}

static void saveToken(const char* value) {
  nvsLock();
  Preferences prefs;
  if (prefs.begin(NVS_NS, false)) {
    prefs.putString("token", value);
    prefs.end();
    Serial.printf("[nvs] device token stored (%u chars)\n", (unsigned)strlen(value));
  } else {
    Serial.println("[nvs] token write failed");
  }
  nvsUnlock();
}

static void savePairing() {
  nvsLock();
  Preferences prefs;
  if (prefs.begin(NVS_NS, false)) {
    prefs.putBool("paired", shadow.paired);
    prefs.putString("pair", shadow.pairCode);
    prefs.end();
  }
  nvsUnlock();
}

static void saveEventId(const char* id) {
  nvsLock();
  Preferences prefs;
  if (prefs.begin(NVS_NS, false)) {
    prefs.putString("eid", id);
    prefs.end();
  }
  nvsUnlock();
}

static bool isNum(JsonVariantConst v) {
  return v.is<int>() || v.is<long>() || v.is<long long>() || v.is<float>() || v.is<unsigned long>();
}

static void copyJsonString(char* dst, size_t n, JsonVariantConst v) {
  const char* s = v.is<const char*>() ? v.as<const char*>() : nullptr;
  if (!s) dst[0] = 0;
  else strlcpy(dst, s, n);
}

static void copyShown(char* dst, size_t n, JsonVariantConst v) {
  const char* s = v.is<const char*>() ? v.as<const char*>() : nullptr;
  sanitizeForDisplay(dst, n, s ? s : "");
}

static void jsonId(JsonVariantConst v, char* dst, size_t n) {
  dst[0] = 0;
  if (v.is<const char*>()) {
    const char* s = v.as<const char*>();
    if (s) strlcpy(dst, s, n);
  } else if (isNum(v)) {
    snprintf(dst, n, "%lld", v.as<long long>());
  }
}

static Mood parseMood(const char* s) {
  if (!s) return MOOD_HAPPY;
  if (strcasecmp(s, "hungry") == 0) return MOOD_HUNGRY;
  if (strcasecmp(s, "sick") == 0) return MOOD_SICK;
  if (strcasecmp(s, "dead") == 0) return MOOD_DEAD;
  if (strcasecmp(s, "happy") == 0) return MOOD_HAPPY;
  Serial.printf("[state] unknown mood \"%s\"\n", s);
  return MOOD_HAPPY;
}

static void applyLinkFields(JsonDocument& doc) {
  if (doc["paired"].is<bool>()) {
    shadow.paired = doc["paired"].as<bool>();
    shadow.linkKnown = true;
  }
  if (doc["pair_code"].is<const char*>()) {
    copyJsonString(shadow.pairCode, sizeof shadow.pairCode, doc["pair_code"]);
    shadow.linkKnown = true;
  }
}

static time_t parseUtc(const char* s) {
  int y, mo, d, h, mi, se;
  if (!s || sscanf(s, "%d-%d-%dT%d:%d:%d", &y, &mo, &d, &h, &mi, &se) != 6) return 0;
  y -= mo <= 2;
  int era = (y >= 0 ? y : y - 399) / 400;
  unsigned yoe = (unsigned)(y - era * 400);
  unsigned doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  long days = (long)era * 146097L + (long)doe - 719468L;
  return (time_t)(days * 86400L + h * 3600L + mi * 60L + se);
}

static bool applyStateFields(JsonDocument& doc, char* eventType, size_t eventTypeLen) {
  eventType[0] = 0;
  if (doc["mood"].is<const char*>()) shadow.mood = parseMood(doc["mood"].as<const char*>());
  if (isNum(doc["health"])) shadow.health = doc["health"].as<float>();
  if (isNum(doc["decay_per_sec"])) shadow.decayPerSec = doc["decay_per_sec"].as<float>();
  if (isNum(doc["minutes_today"])) shadow.minutesToday = doc["minutes_today"].as<int>();
  if (isNum(doc["goal_minutes"])) shadow.goalMinutes = doc["goal_minutes"].as<int>();
  if (isNum(doc["day_seconds_left"])) shadow.daySecondsLeft = doc["day_seconds_left"].as<int>();
  if (isNum(doc["streak"])) shadow.streak = doc["streak"].as<int>();
  if (doc["crunch"].is<bool>()) shadow.crunch = doc["crunch"].as<bool>();
  else if (isNum(doc["crunch"])) shadow.crunch = doc["crunch"].as<int>() != 0;
  if (doc["pet_name"].is<const char*>())
    copyShown(shadow.petName, sizeof shadow.petName, doc["pet_name"]);
  if (doc["kiwi_line"].is<const char*>())
    copyShown(shadow.kiwiLine, sizeof shadow.kiwiLine, doc["kiwi_line"]);

  JsonVariantConst next = doc["next_deadline"];
  if (!next.is<JsonObjectConst>()) {
    shadow.nextPresent = false;
    shadow.nextTitle[0] = 0;
    shadow.nextKind[0] = 0;
    shadow.nextDue = 0;
    Serial.println("[deadline] none");
  } else {
    shadow.nextPresent = true;
    copyShown(shadow.nextTitle, sizeof shadow.nextTitle, next["title"]);
    copyShown(shadow.nextKind, sizeof shadow.nextKind, next["kind"]);
    const char* due = next["due_at"].is<const char*>() ? next["due_at"].as<const char*>() : "";
    shadow.nextDue = parseUtc(due);
    char when[40];
    formatDeadline(when, sizeof when, shadow.nextDue);
    Serial.printf("[deadline] title=\"%s\" kind=%s due=%s -> %s\n",
                  shadow.nextTitle[0] ? shadow.nextTitle : "(none)",
                  shadow.nextKind[0] ? shadow.nextKind : "(none)", due[0] ? due : "(none)", when);
  }

  applyLinkFields(doc);

  JsonVariantConst ev = doc["last_event"];
  if (!ev.is<JsonObject>()) return true;

  char id[64];
  jsonId(ev["id"], id, sizeof id);
  const char* type = ev["type"].is<const char*>() ? ev["type"].as<const char*>() : "";
  if (!id[0]) return true;
  if (strcmp(id, seenEvent) == 0) return true;

  Serial.printf("[state] event %s id=%s\n", type[0] ? type : "?", id);
  strlcpy(seenEvent, id, sizeof seenEvent);
  saveEventId(seenEvent);
  strlcpy(eventType, type, eventTypeLen);
  return true;
}

static void httpNotice(int code, const char* body) {
  char detail[48];
  detail[0] = 0;
  if (body && body[0] == '{') {
    JsonDocument doc;
    if (!deserializeJson(doc, body)) {
      const char* text = nullptr;
      if (doc["error"].is<const char*>()) text = doc["error"].as<const char*>();
      else if (doc["message"].is<const char*>()) text = doc["message"].as<const char*>();
      if (text) strlcpy(detail, text, sizeof detail);
    }
  } else if (body && body[0] == '"') {
    JsonDocument doc;
    if (!deserializeJson(doc, body) && doc.is<const char*>()) {
      strlcpy(detail, doc.as<const char*>(), sizeof detail);
    }
  }
  if (!detail[0] && body && body[0]) strlcpy(detail, body, sizeof detail);
  for (char* p = detail; *p; ++p) {
    if (*p == '\n' || *p == '\r') *p = ' ';
  }

  char line[80];
  if (code > 0 && detail[0]) snprintf(line, sizeof line, "API %d: %s", code, detail);
  else if (code > 0) snprintf(line, sizeof line, "API %d", code);
  else snprintf(line, sizeof line, "API: connection failed");
  char clean[80];
  sanitizeForDisplay(clean, sizeof clean, line);
  stateSetNotice(clean);
}

static bool httpsRequest(const char* method, const char* url, const char* body, char* out, size_t outLen, int* code) {
  out[0] = 0;
  *code = 0;
  Serial.printf("[http] %s %s heap=%u\n", method, url, (unsigned)ESP.getFreeHeap());

  WiFiClientSecure client;
  // TODO: verify the server certificate. On Arduino-ESP32 2.0.17,
  // WiFiClientSecure::setCACertBundle() only works with a bundle you embed
  // yourself (the core does not link a default CA list). Until that bundle
  // is added for API_BASE, skip verification.
  client.setInsecure();

  HTTPClient http;
  if (!http.begin(client, url)) {
    Serial.printf("[http] %s %s begin failed\n", method, url);
    return false;
  }
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  http.setTimeout(8000);
  http.setConnectTimeout(8000);
  http.setReuse(false);
  http.addHeader("Accept", "application/json");
  http.addHeader("Connection", "close");
  if (body) http.addHeader("Content-Type", "application/json");
  if (token[0]) {
    char auth[320];
    snprintf(auth, sizeof auth, "Bearer %s", token);
    http.addHeader("Authorization", auth);
  }

  int status = body ? http.POST((uint8_t*)body, strlen(body)) : http.GET();
  *code = status;

  if (status > 0) {
    WiFiClient* stream = http.getStreamPtr();
    size_t n = 0;
    int expected = http.getSize();
    uint32_t start = millis();
    while (stream && n + 1 < outLen && millis() - start < 8000) {
      if (expected == 0) break;
      if (expected > 0 && (int)n >= expected) break;
      int avail = stream->available();
      if (avail <= 0) {
        if (!stream->connected()) break;
        delay(1);
        continue;
      }
      size_t room = outLen - 1 - n;
      if ((size_t)avail < room) room = (size_t)avail;
      int got = stream->readBytes((uint8_t*)out + n, room);
      if (got <= 0) break;
      n += (size_t)got;
    }
    out[n] = 0;
    if (n + 1 >= outLen) Serial.println("[http] response truncated");
  } else {
    Serial.printf("[http] %s %s error %s\n", method, url, http.errorToString(status).c_str());
  }

  Serial.printf("[http] %s %s -> %d\n", method, url, status);
  if (out[0]) Serial.println(out);
  else if (status <= 0) Serial.println(http.errorToString(status));
  http.end();
  return status >= 200 && status < 300;
}

static bool parseDoc(const char* json, JsonDocument& doc) {
  DeserializationError err = deserializeJson(doc, json);
  if (err) {
    Serial.printf("[http] json: %s\n", err.c_str());
    return false;
  }
  return true;
}

static bool doRegister() {
  char id[13];
  if (!deviceId(id)) {
    Serial.printf("[pair] bad device_id \"%s\"\n", id);
    stateSetNotice("API 400: Invalid device_id");
    return false;
  }
  JsonDocument body;
  body["device_id"] = id;
  body["fw"] = FW_VERSION;
  char raw[160];
  size_t n = serializeJson(body, raw, sizeof raw);
  if (n == 0 || n >= sizeof raw) {
    Serial.println("[http] register body did not fit");
    stateSetNotice("API: bad request");
    return false;
  }
  Serial.printf("[http] register body %s\n", raw);

  char url[180];
  snprintf(url, sizeof url, "%s/device-register", API_BASE);
  static char response[1280];
  int code = 0;
  if (!httpsRequest("POST", url, raw, response, sizeof response, &code)) {
    httpNotice(code, response);
    return false;
  }

  JsonDocument doc;
  if (!parseDoc(response, doc)) {
    stateSetNotice("API 200: bad JSON");
    return false;
  }

  const char* tok = doc["device_token"].is<const char*>() ? doc["device_token"].as<const char*>() : "";
  if (tok && tok[0]) {
    if (strlen(tok) >= sizeof token) {
      Serial.println("[nvs] device token too long");
      stateSetNotice("API 200: token too long");
      return false;
    }
    if (strcmp(token, tok) != 0) {
      strlcpy(token, tok, sizeof token);
      saveToken(token);
    }
    hasToken = true;
  }
  if (!token[0]) {
    Serial.println("[http] register returned no device_token");
    stateSetNotice("API 200: no device_token");
    return false;
  }

  applyLinkFields(doc);
  savePairing();
  statePublish(shadow, nullptr);
  stateSetNotice("");
  return true;
}

static bool doPoll() {
  char url[180];
  snprintf(url, sizeof url, "%s/device-state", API_BASE);
  static char response[1280];
  int code = 0;
  if (!httpsRequest("GET", url, nullptr, response, sizeof response, &code)) {
    if (code == 401) {
      Serial.println("[http] token rejected, registering again");
      token[0] = 0;
      hasToken = false;
      saveToken("");
    }
    httpNotice(code, response);
    return false;
  }

  JsonDocument doc;
  if (!parseDoc(response, doc)) {
    stateSetNotice("API 200: bad JSON");
    return false;
  }

  char eventType[24];
  applyStateFields(doc, eventType, sizeof eventType);
  shadow.haveServer = true;
  shadow.lastSyncAt = millis();
  shadow.sampledAt = shadow.lastSyncAt;
  savePairing();
  statePublish(shadow, eventType[0] ? eventType : nullptr);
  stateSetOnline(true);
  stateSetNotice("");
  return true;
}

static void netTask(void*) {
  Serial.println("[net] task started");
  uint32_t nextAt = 0;
  bool wasUp = false;
  for (;;) {
    bool up = WiFi.status() == WL_CONNECTED;
    if (!up || portalUp) {
      wasUp = false;
      vTaskDelay(pdMS_TO_TICKS(100));
      continue;
    }
    uint32_t now = millis();
    if (!wasUp) nextAt = now;
    wasUp = true;
    if ((int32_t)(now - nextAt) < 0) {
      vTaskDelay(pdMS_TO_TICKS(50));
      continue;
    }

    bool ok;
    if (!token[0]) {
      ok = doRegister();
      if (ok) ok = doPoll();
    } else {
      ok = doPoll();
      if (!token[0]) {
        stateSetOnline(false);
        nextAt = millis();
        vTaskDelay(pdMS_TO_TICKS(50));
        continue;
      }
    }

    if (!ok) stateSetOnline(false);
    nextAt = millis() + (ok ? POLL_INTERVAL_MS : POLL_BACKOFF_MS);
    vTaskDelay(pdMS_TO_TICKS(50));
  }
}

void netPrepare() {
  nvsMu = xSemaphoreCreateMutex();
  memset(&shadow, 0, sizeof shadow);
  shadow.mood = MOOD_HAPPY;
  token[0] = 0;
  seenEvent[0] = 0;
  loadNvs();
  statePublish(shadow, nullptr);
  Serial.printf("[cfg] API %s\n", API_BASE);
}

void netStartRadio() {
  Serial.println("[wifi] starting radio");
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.persistent(true);
  WiFi.onEvent(onWifiEvent);

  wm.setDebugOutput(true, WM_DEBUG_NOTIFY);  // toggled off by netSetSerialQuiet
  wm.setConfigPortalBlocking(false);
  wm.setConnectTimeout(20);
  wm.setConnectRetries(1);
  wm.setCaptivePortalEnable(true);
  wm.setConfigPortalTimeout(0);

  radioStarted = true;
  char id[13];
  if (deviceId(id)) Serial.printf("[pair] device_id %s\n", id);
  else Serial.println("[pair] device_id not ready");

  if (staCredentialsSaved()) {
    Serial.println("[wifi] saved network, connecting");
    WiFi.begin();
    applyTxPower();
  } else {
    wantPortal = true;
    Serial.printf("[wifi] no saved network, portal %s\n", WIFI_AP_NAME);
    wm.startConfigPortal(WIFI_AP_NAME);
    applyTxPower();
    portalUp = wm.getConfigPortalActive();
    IPAddress ip = WiFi.softAPIP();
    Serial.printf("[wifi] portal active=%d ip=%u.%u.%u.%u\n", portalUp ? 1 : 0, ip[0], ip[1], ip[2], ip[3]);
  }

  if (xTaskCreate(netTask, "kiwi-net", 24576, nullptr, 1, &netHandle) != pdPASS) {
    Serial.println("[net] task create failed");
  }
}

NetPhase netPhase() {
  if (!radioStarted) return NET_BOOT;
  if (portalUp || (wantPortal && WiFi.status() != WL_CONNECTED)) return NET_PORTAL;
  if (WiFi.status() != WL_CONNECTED) return NET_WIFI;
  if (!hasToken) return NET_REGISTER;
  return NET_READY;
}

void netLoop() {
  if (!radioStarted) return;
  if (wantPortal && !wm.getConfigPortalActive() && WiFi.status() != WL_CONNECTED) {
    static uint32_t retryAt = 0;
    if (millis() - retryAt > 5000) {
      retryAt = millis();
      Serial.printf("[wifi] restarting portal %s\n", WIFI_AP_NAME);
      wm.startConfigPortal(WIFI_AP_NAME);
      applyTxPower();
    }
  }

  wm.process();
  portalUp = wm.getConfigPortalActive();

  bool up = WiFi.status() == WL_CONNECTED;
  if (up && !wifiWasUp) {
    applyTxPower();
    WiFi.setAutoReconnect(true);
    hasJoined = true;
    if (wantPortal) {
      wantPortal = false;
      Serial.println("[wifi] credentials saved");
    }
    Serial.printf("[wifi] connected ssid=%s ip=%s rssi=%d\n", WiFi.SSID().c_str(),
                  WiFi.localIP().toString().c_str(), WiFi.RSSI());
    configTzTime("MST7MDT,M3.2.0,M11.1.0", "pool.ntp.org", "time.nist.gov");
  } else if (!up && wifiWasUp) {
    Serial.println("[wifi] disconnected");
    stateSetOnline(false);
  }
  wifiWasUp = up;
}

bool netWifiUp() { return WiFi.status() == WL_CONNECTED; }
bool netPortalUp() { return portalUp; }
bool netHasJoined() { return hasJoined; }

void netFactoryReset() {
  Serial.println("[sys] wipe Wi-Fi + token, rebooting into setup");
  nvsLock();
  if (netHandle) vTaskSuspend(netHandle);
  Preferences prefs;
  if (prefs.begin(NVS_NS, false)) {
    prefs.clear();
    prefs.end();
    Serial.println("[nvs] cleared");
  }
  nvsUnlock();
  wm.resetSettings();
  delay(100);
  ESP.restart();
}

void netSetSerialQuiet(bool quiet) {
  if (quiet) wm.setDebugOutput(false);
  else wm.setDebugOutput(true, WM_DEBUG_NOTIFY);
}
