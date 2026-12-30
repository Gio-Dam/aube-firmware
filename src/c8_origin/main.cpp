#include <Arduino.h>
#include <WiFi.h>
#include <Adafruit_NeoPixel.h>
#include <time.h>
#include <ArduinoJson.h>
#include <IRrecv.h>
#include <IRremoteESP8266.h>

#include "aube_types.h"
#include "nvs_manager.h"
#include "wifi_manager.h"
#include "ota_manager.h"
#include "scheduler.h"
#include "mqtt_manager.h"
#include "alert_manager.h"

// ── Hardware constants ───────────────────────────────────────────────────────
#define HARDWARE_MODEL   "c8-origin"
#define FIRMWARE_VERSION "v0.1.1"
#define API_BASE_URL     "https://iot.comm-unic8.fr"
#define PIN              5
#define LEDS_PER_WRAP    4
#define IR_RECV_PIN      4

// NEC codes (télécommande 24 boutons, relevés le 2026-12-21)
#define IR_ON            0x00FFA05FUL
#define IR_OFF           0x00FF20DFUL
#define IR_BRI_UP        0x00FF609FUL
#define IR_BRI_DOWN      0x00FFE01FUL
#define IR_HUE_UP        0x00FF906FUL
#define IR_HUE_DOWN      0x00FF10EFUL
#define IR_WHITE_WARM    0x00FF50AFUL
#define IR_WHITE_COLD    0x00FFD02FUL
#define IR_PRESET1       0x00FFB04FUL
#define IR_PRESET2       0x00FF30CFUL
#define IR_PRESET3       0x00FF708FUL
#define IR_PRESET4       0x00FFF00FUL
#define IR_EFFECT_PREV   0x00FFA857UL
#define IR_EFFECT_NEXT   0x00FF28D7UL
#define IR_SPEED_UP      0x00FF6897UL
#define IR_SPEED_DOWN    0x00FFE817UL
#define IR_PAIR          0x00FF9867UL
#define IR_CONFIRM       0x00FF18E7UL
#define IR_LEAVE         0x00FF58A7UL

// ── Capabilities ─────────────────────────────────────────────────────────────
const char* SUPPORTED_EFFECTS[] = {
  "static", "breathe", "pulse", "wave", "color_cycle", "rainbow",
  "chase", "sparkle", "fire", "meteor", "strobe", "police",
  "scanner", "twinkle", "timer", "nightlight", "sunrise", "sunset",
  "lighthouse", "barber_pole", "matrix", "dna"
};
const int NUM_SUPPORTED_EFFECTS = sizeof(SUPPORTED_EFFECTS) / sizeof(SUPPORTED_EFFECTS[0]);

// ── MQTT config ───────────────────────────────────────────────────────────────
const MqttManager::Config MQTT_CFG = {
  "76.13.43.190", 1883, "lampe_user", "56nq2fd4ntt2yw9g", 1024
};

// ── State ─────────────────────────────────────────────────────────────────────
LampState      state;
DayConfig      weeklySchedules[7];
OneTimeSchedule oneTimeConfig = { false, 7, 0, 30, false, 22, 0, 30 };
String         exceptions[10];
int            numExceptions = 0;
GroupConfig    groupConfig;
uint16_t       numLeds = 30;
String         chipId;
String         claimToken;

// ── LED strip ─────────────────────────────────────────────────────────────────
Adafruit_NeoPixel strip(1, PIN, NEO_GRB + NEO_KHZ800);

// ── Color palettes ────────────────────────────────────────────────────────────
const uint32_t wakeUpColors[7] = {
  0x000000, 0x08081A, 0x2B164D, 0x8B2252, 0xFF4040, 0xFF7F00, 0xFFE4B5
};
const uint32_t sleepColors[7] = {
  0xFFF1E0, 0xFFB90F, 0xFF6103, 0xB22222, 0x191970, 0x000022, 0x000000
};

// ── WiFi state ────────────────────────────────────────────────────────────────
bool          wifiProvisioned = false;
int           wifiFailedAttempts = 0;
unsigned long lastWifiReconnectAttempt = 0;
unsigned long lastUpdate = 0;
bool          isTimeInitialized = false;

// ── Pairing IR ────────────────────────────────────────────────────────────────
enum PairingState { PAIRING_IDLE, PAIRING_SEARCHING, PAIRING_CONFIRMED };
PairingState     pairingState       = PAIRING_IDLE;
const String     PAIRING_TOPIC      = "communic8/pairing/announce";
unsigned long    pairingBlinkLast   = 0;
bool             pairingBlinkOn     = false;
String           pairingMembers[10];
int              pairingMemberCount = 0;
static enum PendingPairAction { PA_NONE, PA_SEARCH_REPLY, PA_CONFIRM_JOIN, PA_LEAVE_CLEANUP } s_pendingPairAction = PA_NONE;
static String s_pendingPairGroupId;

// ── IR receiver ───────────────────────────────────────────────────────────────
IRrecv         irRecv(IR_RECV_PIN, 1024, 50, true);
decode_results irResults;

// ── Forward declarations ──────────────────────────────────────────────────────
void checkForUpdates();
void startPairing();
void confirmPairing();
void leavePairing();
void handleIrCommand(uint32_t code);

// ── LED helpers ───────────────────────────────────────────────────────────────

void pulseOrange() {
  float val = (sin(millis() / 500.0) + 1.0) / 2.0;
  strip.fill(strip.Color((uint8_t)(val * 255), (uint8_t)(val * 100), 0));
  strip.show();
}

uint32_t getColorForProgress(float progress, uint32_t* colors, int count) {
  if (count == 0) return strip.Color(0, 0, 0);
  if (count == 1) return colors[0];
  if (progress <= 0.0f) return colors[0];
  if (progress >= 1.0f) return colors[count - 1];
  float scaled = progress * (count - 1);
  int index = (int)scaled;
  float fraction = scaled - index;
  int r1 = (colors[index] >> 16) & 0xFF, g1 = (colors[index] >> 8) & 0xFF, b1 = colors[index] & 0xFF;
  int r2 = (colors[index+1] >> 16) & 0xFF, g2 = (colors[index+1] >> 8) & 0xFF, b2 = colors[index+1] & 0xFF;
  return strip.Color(r1 + (r2-r1)*fraction, g1 + (g2-g1)*fraction, b1 + (b2-b1)*fraction);
}

uint32_t getSmoothColorForProgress(float progress, const uint32_t* colors, int count, float brightnessScale) {
  if (count == 0) return strip.Color(0, 0, 0);
  if (progress <= 0.0f) progress = 0.0f;
  if (progress >= 1.0f) progress = 0.99999f;
  float scaled = progress * (count - 1);
  int index = (int)scaled;
  float fraction = scaled - index;
  float r1 = (colors[index] >> 16) & 0xFF, g1 = (colors[index] >> 8) & 0xFF, b1 = colors[index] & 0xFF;
  float r2 = (colors[index+1] >> 16) & 0xFF, g2 = (colors[index+1] >> 8) & 0xFF, b2 = colors[index+1] & 0xFF;
  return strip.Color(
    (uint8_t)((r1 + (r2-r1)*fraction) * brightnessScale),
    (uint8_t)((g1 + (g2-g1)*fraction) * brightnessScale),
    (uint8_t)((b1 + (b2-b1)*fraction) * brightnessScale)
  );
}

uint32_t getWrappedColorForProgress(float progress, uint32_t* colors, int count) {
  if (count == 0) return strip.Color(0, 0, 0);
  if (count == 1) return colors[0];
  progress = progress - (long)progress;
  if (progress < 0) progress += 1.0;
  float scaled = progress * count;
  int index = (int)scaled;
  float fraction = scaled - index;
  int next = (index + 1) % count;
  int r1 = (colors[index] >> 16) & 0xFF, g1 = (colors[index] >> 8) & 0xFF, b1 = colors[index] & 0xFF;
  int r2 = (colors[next] >> 16) & 0xFF, g2 = (colors[next] >> 8) & 0xFF, b2 = colors[next] & 0xFF;
  return strip.Color(r1 + (r2-r1)*fraction, g1 + (g2-g1)*fraction, b1 + (b2-b1)*fraction);
}

// ── HSV helpers ───────────────────────────────────────────────────────────────

struct HsvColor { float h, s, v; };

HsvColor rgbToHsv(uint8_t r, uint8_t g, uint8_t b) {
  float rf = r / 255.0f, gf = g / 255.0f, bf = b / 255.0f;
  float cMax = max(rf, max(gf, bf));
  float cMin = min(rf, min(gf, bf));
  float delta = cMax - cMin;
  HsvColor hsv = { 0.0f, 0.0f, cMax };
  if (delta < 0.001f) return hsv;
  hsv.s = delta / cMax;
  if (cMax == rf)      hsv.h = 60.0f * fmod((gf - bf) / delta, 6.0f);
  else if (cMax == gf) hsv.h = 60.0f * ((bf - rf) / delta + 2.0f);
  else                 hsv.h = 60.0f * ((rf - gf) / delta + 4.0f);
  if (hsv.h < 0) hsv.h += 360.0f;
  return hsv;
}

void hsvToRgb(HsvColor hsv, uint8_t& r, uint8_t& g, uint8_t& b) {
  float c = hsv.v * hsv.s;
  float x = c * (1.0f - fabsf(fmod(hsv.h / 60.0f, 2.0f) - 1.0f));
  float m = hsv.v - c;
  float rf = 0.0f, gf = 0.0f, bf = 0.0f;
  int sector = (int)(hsv.h / 60.0f) % 6;
  if      (sector == 0) { rf = c; gf = x; }
  else if (sector == 1) { rf = x; gf = c; }
  else if (sector == 2) { gf = c; bf = x; }
  else if (sector == 3) { gf = x; bf = c; }
  else if (sector == 4) { rf = x; bf = c; }
  else                  { rf = c; bf = x; }
  r = (uint8_t)((rf + m) * 255.0f);
  g = (uint8_t)((gf + m) * 255.0f);
  b = (uint8_t)((bf + m) * 255.0f);
}

// ── Spotify sync ──────────────────────────────────────────────────────────────

void handleSpotifySync() {
  if (!state.isSpotifySyncActive) return;
  struct timeval tv_now;
  gettimeofday(&tv_now, NULL);
  int64_t currentMs = (int64_t)tv_now.tv_sec * 1000L + (int64_t)tv_now.tv_usec / 1000L;
  if (state.currentSpotifyBeatIndex < state.spotifyBeatsCount) {
    int64_t nextBeatMs = state.spotifyBeats[state.currentSpotifyBeatIndex];
    int64_t diff = currentMs - nextBeatMs;
    int brightness = 10;
    if (diff < -100) {
      if (state.currentSpotifyBeatIndex > 0) {
        int64_t prevDiff = currentMs - state.spotifyBeats[state.currentSpotifyBeatIndex - 1];
        if (prevDiff > 0 && prevDiff < 400) brightness = map(prevDiff, 0, 400, state.globalBrightness, 10);
      }
    } else if (diff >= -100 && diff <= 0) {
      brightness = map(diff, -100, 0, 10, state.globalBrightness);
    } else if (diff > 0 && diff < 400) {
      brightness = map(diff, 0, 400, state.globalBrightness, 10);
    } else if (diff >= 400) {
      state.currentSpotifyBeatIndex++;
      brightness = 10;
    }
    brightness = constrain(brightness, 10, state.globalBrightness);
    strip.setBrightness(brightness);
    for (int i = 0; i < numLeds; i++)
      strip.setPixelColor(i, strip.Color(state.currentR, state.currentG, state.currentB));
    strip.show();
  } else {
    strip.setBrightness(10);
    strip.show();
  }
}

// ── OTA ───────────────────────────────────────────────────────────────────────

void checkForUpdates() {
  static int lastPercent = -1;
  lastPercent = -1;  // reset at start so retries work correctly
  for (int i = 0; i < 3; i++) {
    strip.fill(strip.Color(255, 100, 0)); strip.show(); delay(300);
    strip.clear(); strip.show(); delay(300);
  }
  OtaManager::checkForUpdates(
    chipId, FIRMWARE_VERSION, API_BASE_URL,
    [](const String& msg) { MqttManager::log(msg); },
    [](int progress, int total) {
      int percent = (progress * 100) / total;
      int ledsToLight = (percent * numLeds) / 100;
      strip.clear();
      for (int i = 0; i < ledsToLight; i++) strip.setPixelColor(i, strip.Color(255, 0, 0));
      strip.show();
      if (percent != lastPercent && percent % 5 == 0) {
        lastPercent = percent;
        MqttManager::publishOtaProgress(percent);
      }
    }
  );
}

// ── Pairing ───────────────────────────────────────────────────────────────────

static void onPairingMessage(const char* topic, byte* payload, unsigned int len) {
  JsonDocument doc;
  if (deserializeJson(doc, payload, len)) return;
  String action   = doc["action"]  | "";
  String senderId = doc["chipId"]  | "";
  if (senderId == chipId) return;  // ignore ses propres messages

  if (action == "search" && pairingState == PAIRING_SEARCHING) {
    for (int i = 0; i < pairingMemberCount; i++)
      if (pairingMembers[i] == senderId) return;
    if (pairingMemberCount < 10) pairingMembers[pairingMemberCount++] = senderId;
    // Queue reply — cannot call publishExtra inside MQTT callback (re-entrant)
    s_pendingPairAction = PA_SEARCH_REPLY;
  }

  if (action == "confirm") {
    if (pairingState != PAIRING_SEARCHING) return;  // guard: only act when searching
    JsonArrayConst members = doc["members"].as<JsonArrayConst>();
    bool included = false;
    for (JsonVariantConst v : members)
      if (v.as<String>() == chipId) { included = true; break; }
    if (!included) return;

    String groupId = doc["groupId"] | "";
    // Queue group join — cannot call updateGroupSubscriptions inside MQTT callback
    s_pendingPairGroupId = groupId;
    s_pendingPairAction  = PA_CONFIRM_JOIN;
  }

  if (action == "leave") {
    // Remove from local members list
    for (int i = 0; i < pairingMemberCount; i++) {
      if (pairingMembers[i] == senderId) {
        for (int j = i; j < pairingMemberCount - 1; j++) pairingMembers[j] = pairingMembers[j + 1];
        pairingMemberCount--;
        break;
      }
    }
    // Queue group cleanup — cannot call updateGroupSubscriptions inside callback
    s_pendingPairAction = PA_LEAVE_CLEANUP;
  }
}

void startPairing() {
  if (pairingState != PAIRING_IDLE) return;
  pairingState = PAIRING_SEARCHING;
  pairingMemberCount = 0;
  pairingMembers[pairingMemberCount++] = chipId;
  MqttManager::setCustomTopicCallback(onPairingMessage);
  MqttManager::subscribeExtra(PAIRING_TOPIC);
  JsonDocument doc;
  doc["chipId"] = chipId;
  doc["action"] = "search";
  String out; serializeJson(doc, out);
  MqttManager::publishExtra(PAIRING_TOPIC, out);
  pairingBlinkLast = millis();
}

void confirmPairing() {
  if (pairingState != PAIRING_SEARCHING) return;
  String groupId = "ir-" + chipId;
  JsonDocument doc;
  doc["chipId"]  = chipId;
  doc["action"]  = "confirm";
  doc["groupId"] = groupId;
  JsonArray arr = doc["members"].to<JsonArray>();
  for (int i = 0; i < pairingMemberCount; i++) arr.add(pairingMembers[i]);
  String out; serializeJson(doc, out);
  // Protocol assumption: only the lamp that pressed CONFIRM triggers this.
  // If two lamps press CONFIRM simultaneously, they create two separate groups.
  // This is acceptable for the 2-lamp use case; a consensus protocol is not warranted.
  MqttManager::publishExtra(PAIRING_TOPIC, out);

  GroupConfig newConfig = groupConfig;
  bool alreadyIn = false;
  for (int i = 0; i < newConfig.numGroups; i++)
    if (newConfig.groups[i] == groupId) { alreadyIn = true; break; }
  if (!alreadyIn && newConfig.numGroups < 10)
    newConfig.groups[newConfig.numGroups++] = groupId;
  MqttManager::updateGroupSubscriptions(newConfig);
  groupConfig = newConfig;
  pairingState = PAIRING_CONFIRMED;
}

void leavePairing() {
  if (pairingState == PAIRING_IDLE) return;
  JsonDocument doc;
  doc["chipId"] = chipId;
  doc["action"] = "leave";
  String out; serializeJson(doc, out);
  MqttManager::publishExtra(PAIRING_TOPIC, out);

  GroupConfig newConfig;
  for (int i = 0; i < groupConfig.numGroups; i++)
    if (!groupConfig.groups[i].startsWith("ir-"))
      newConfig.groups[newConfig.numGroups++] = groupConfig.groups[i];
  MqttManager::updateGroupSubscriptions(newConfig);
  groupConfig = newConfig;
  MqttManager::unsubscribeExtra(PAIRING_TOPIC);
  pairingState       = PAIRING_IDLE;
  pairingMemberCount = 0;
}

// ── IR command handler ────────────────────────────────────────────────────────

void handleIrCommand(uint32_t code) {
  AlertManager::end(state);  // la télécommande reprend la main sur une alerte
  state.isLiveMode = true;
  state.userHasManualControl = true;

  switch (code) {
    case IR_ON:
      state.isLampOn = true;
      break;
    case IR_OFF:
      state.isLampOn = false;
      break;
    case IR_BRI_UP:
      state.globalBrightness = constrain(state.globalBrightness + 25, 10, 255);
      break;
    case IR_BRI_DOWN:
      state.globalBrightness = constrain(state.globalBrightness - 25, 10, 255);
      break;
    case IR_HUE_UP: {
      HsvColor hsv = rgbToHsv(state.targetR, state.targetG, state.targetB);
      hsv.h = fmod(hsv.h + 15.0f, 360.0f);
      if (hsv.s < 0.1f) { hsv.s = 1.0f; hsv.v = 1.0f; }
      hsvToRgb(hsv, state.targetR, state.targetG, state.targetB);
      break;
    }
    case IR_HUE_DOWN: {
      HsvColor hsv = rgbToHsv(state.targetR, state.targetG, state.targetB);
      hsv.h = fmod(hsv.h - 15.0f + 360.0f, 360.0f);
      if (hsv.s < 0.1f) { hsv.s = 1.0f; hsv.v = 1.0f; }
      hsvToRgb(hsv, state.targetR, state.targetG, state.targetB);
      break;
    }
    case IR_WHITE_WARM:
      state.targetR = 255; state.targetG = 147; state.targetB = 41;
      state.currentEffect = "static";
      break;
    case IR_WHITE_COLD:
      state.targetR = 255; state.targetG = 255; state.targetB = 251;
      state.currentEffect = "static";
      break;
    case IR_PRESET1:
      state.targetR = 255; state.targetG = 100; state.targetB = 0;
      state.currentEffect = "static";
      break;
    case IR_PRESET2:
      state.targetR = 128; state.targetG = 0;   state.targetB = 255;
      state.currentEffect = "static";
      break;
    case IR_PRESET3:
      state.targetR = 0;   state.targetG = 200; state.targetB = 255;
      state.currentEffect = "static";
      break;
    case IR_PRESET4:
      state.targetR = 0;   state.targetG = 200; state.targetB = 50;
      state.currentEffect = "static";
      break;
    case IR_EFFECT_PREV: {
      int idx = 0;
      for (int i = 0; i < NUM_SUPPORTED_EFFECTS; i++)
        if (state.currentEffect == SUPPORTED_EFFECTS[i]) { idx = i; break; }
      state.currentEffect = SUPPORTED_EFFECTS[(idx - 1 + NUM_SUPPORTED_EFFECTS) % NUM_SUPPORTED_EFFECTS];
      break;
    }
    case IR_EFFECT_NEXT: {
      int idx = 0;
      for (int i = 0; i < NUM_SUPPORTED_EFFECTS; i++)
        if (state.currentEffect == SUPPORTED_EFFECTS[i]) { idx = i; break; }
      state.currentEffect = SUPPORTED_EFFECTS[(idx + 1) % NUM_SUPPORTED_EFFECTS];
      break;
    }
    case IR_SPEED_UP:
      state.effectSpeed = constrain(state.effectSpeed + 10, 1, 255);
      break;
    case IR_SPEED_DOWN:
      state.effectSpeed = constrain(state.effectSpeed - 10, 1, 255);
      break;
    case IR_PAIR:
      startPairing();
      return;
    case IR_CONFIRM:
      confirmPairing();
      return;
    case IR_LEAVE:
      leavePairing();
      return;
    default:
      return;
  }

  MqttManager::publishState();
}

// ── Setup ─────────────────────────────────────────────────────────────────────

void setup() {
  Serial.begin(115200);

  uint64_t mac = ESP.getEfuseMac();
  char buf[18];
  snprintf(buf, sizeof(buf), "%04X%08X", (uint16_t)(mac >> 32), (uint32_t)mac);
  chipId = String(buf);

  // Load persisted config
  numLeds = NvsManager::loadNumLeds(30);
  NvsManager::loadSchedules(weeklySchedules, 7);
  NvsManager::loadExceptions(exceptions, numExceptions, 10);
  NvsManager::loadGroups(groupConfig.groups, groupConfig.numGroups, 10);

  // LED strip
  strip.updateLength(numLeds);
  strip.begin();
  strip.clear();
  strip.show();
  irRecv.enableIRIn();

  Serial.println("\n==========================================");
  Serial.println("CHIP ID     : " + chipId);
  Serial.println("API_BASE_URL: " + String(API_BASE_URL));
  Serial.println("==========================================\n");

  // WiFi credentials loaded first (claimToken needed for MqttManager)
  String ssid, pass;
  NvsManager::loadWifi(ssid, pass, claimToken);

  // MQTT setup (configuration only — no connection yet)
  MqttManager::setup(
    MQTT_CFG, chipId, FIRMWARE_VERSION, HARDWARE_MODEL, claimToken,
    state, weeklySchedules, oneTimeConfig,
    exceptions, numExceptions,
    numLeds, groupConfig,
    SUPPORTED_EFFECTS, NUM_SUPPORTED_EFFECTS,
    []() { checkForUpdates(); },
    []() { delay(500); ESP.restart(); },
    []() { NvsManager::clearWifi(); delay(500); ESP.restart(); }
  );

  WifiManager::APConfig apCfg = { chipId, API_BASE_URL, claimToken };
  auto onSaved = [](const String& s, const String& p, const String& t) {
    NvsManager::saveWifi(s, p, t);
  };

  if (ssid.length() > 0) {
    wifiProvisioned = WifiManager::connect(ssid, pass, []() { pulseOrange(); delay(20); });
    strip.clear(); strip.show();
    if (!wifiProvisioned) {
      WifiManager::startAP(apCfg, onSaved);
    } else {
      checkForUpdates();
      Scheduler::setup();
      isTimeInitialized = true;
    }
  } else {
    WifiManager::startAP(apCfg, onSaved);
  }
}

// ── Loop ──────────────────────────────────────────────────────────────────────

void loop() {
  // ── IR — toujours traité en premier, fonctionne sans WiFi ──
  if (irRecv.decode(&irResults)) {
    if (!irResults.repeat && irResults.decode_type == NEC)
      handleIrCommand((uint32_t)irResults.value);
    irRecv.resume();
  }

  // ── Mode AP ──
  if (WifiManager::isInAPMode()) {
    WifiManager::handleClient();
    if (!state.userHasManualControl) {
      unsigned long now = millis();
      if (now - lastUpdate > 500) {
        lastUpdate = now;
        static bool ledState = false;
        ledState ? strip.fill(strip.Color(0, 0, 255)) : strip.clear();
        strip.show();
        ledState = !ledState;
      }
      return;  // clignote bleu tant que l'IR n'a pas pris le contrôle
    }
    // IR a pris le contrôle → passe au rendu normal sans WiFi
  }

  // ── Mode pairing ──
  if (pairingState == PAIRING_SEARCHING) {
    MqttManager::maintain();
    if (MqttManager::isConnected()) MqttManager::processLoop();

    // Process deferred pairing actions (must run after processLoop, not inside callback)
    if (s_pendingPairAction != PA_NONE) {
      PendingPairAction act = s_pendingPairAction;
      s_pendingPairAction = PA_NONE;
      if (act == PA_SEARCH_REPLY) {
        JsonDocument reply;
        reply["chipId"] = chipId;
        reply["action"] = "search";
        String out; serializeJson(reply, out);
        MqttManager::publishExtra(PAIRING_TOPIC, out);
      } else if (act == PA_CONFIRM_JOIN) {
        GroupConfig newConfig = groupConfig;
        bool alreadyIn = false;
        for (int i = 0; i < newConfig.numGroups; i++)
          if (newConfig.groups[i] == s_pendingPairGroupId) { alreadyIn = true; break; }
        if (!alreadyIn && newConfig.numGroups < 10)
          newConfig.groups[newConfig.numGroups++] = s_pendingPairGroupId;
        MqttManager::updateGroupSubscriptions(newConfig);
        groupConfig = newConfig;
        pairingState = PAIRING_CONFIRMED;
      } else if (act == PA_LEAVE_CLEANUP) {
        GroupConfig newConfig;
        for (int i = 0; i < groupConfig.numGroups; i++)
          if (!groupConfig.groups[i].startsWith("ir-"))
            newConfig.groups[newConfig.numGroups++] = groupConfig.groups[i];
        MqttManager::updateGroupSubscriptions(newConfig);
        groupConfig = newConfig;
      }
    }

    unsigned long nowP = millis();
    if (nowP - pairingBlinkLast >= 500) {
      pairingBlinkLast = nowP;
      pairingBlinkOn = !pairingBlinkOn;
      pairingBlinkOn ? strip.fill(strip.Color(0, 0, 255)) : strip.clear();
      strip.show();
    }
    if (irRecv.decode(&irResults)) {
      if (!irResults.repeat && irResults.decode_type == NEC)
        handleIrCommand((uint32_t)irResults.value);
      irRecv.resume();
    }
    return;
  }

  // ── WiFi maintenance ──
  if (wifiProvisioned && WiFi.status() != WL_CONNECTED) {
    WifiManager::handleDisconnection(
      wifiProvisioned, wifiFailedAttempts, 6, lastWifiReconnectAttempt,
      []() { pulseOrange(); },
      []() {
        WiFi.disconnect();
        strip.clear(); strip.show();
        WifiManager::APConfig apCfg = { chipId, API_BASE_URL, claimToken };
        WifiManager::startAP(apCfg, [](const String& s, const String& p, const String& t) {
          NvsManager::saveWifi(s, p, t);
        });
      }
    );
    return;
  }

  // WiFi reconnected
  if (wifiProvisioned && wifiFailedAttempts > 0 && WiFi.status() == WL_CONNECTED) {
    wifiFailedAttempts = 0;
    strip.clear(); strip.show();
    checkForUpdates();
  }

  // ── MQTT + Scheduler ──
  MqttManager::maintain();
  if (isTimeInitialized) Scheduler::update();

  unsigned long now = millis();

  // Delayed state publish
  if (state.pendingStatePublish && now - state.lastPendingPublishTime > 100) {
    MqttManager::publishState();
    state.pendingStatePublish = false;
    state.lastPendingPublishTime = now;
  }

  if (MqttManager::isConnected()) MqttManager::processLoop();

  if (now - lastUpdate > 20) {
    lastUpdate = now;

    if (wifiProvisioned && WiFi.status() == WL_CONNECTED) {
      if (isTimeInitialized) {
        Scheduler::check(state, weeklySchedules, oneTimeConfig, exceptions, numExceptions,
                         []() { MqttManager::publishState(); });

        // OTA check at noon
        static int lastOtaMinute = -1;
        struct timeval tv; gettimeofday(&tv, NULL);
        struct tm timeinfo;
        localtime_r(&tv.tv_sec, &timeinfo);
        int totalMin = timeinfo.tm_hour * 60 + timeinfo.tm_min;
        if (timeinfo.tm_hour == 12 && timeinfo.tm_min == 0 && lastOtaMinute != totalMin) {
          lastOtaMinute = totalMin;
          checkForUpdates();
        }

        // Rapport journalier à 23h50 UTC — une fois par jour
        static int lastDailyReportMin = -1;
        {
          struct timeval tvD; gettimeofday(&tvD, NULL);
          struct tm tmD; gmtime_r(&tvD.tv_sec, &tmD);
          int totalMinD = tmD.tm_hour * 60 + tmD.tm_min;
          if (tmD.tm_hour == 23 && tmD.tm_min == 50 && lastDailyReportMin != totalMinD) {
            lastDailyReportMin = totalMinD;
            if (state.isAutoMode) {
              if (state.dailyActualSleepHour < 0) state.dailyActualSleepHour = 23;
              JsonDocument dailyDoc;
              dailyDoc["sunriseSimulated"] = state.dailySunriseSimulated;
              dailyDoc["sunsetSimulated"]  = state.dailySunsetSimulated;
              dailyDoc["actualWakeHour"]   = state.dailyActualWakeHour;
              dailyDoc["actualSleepHour"]  = state.dailyActualSleepHour;
              dailyDoc["blueAfter21h"]     = false;  // auto mode garantit pas de lumière bleue avant sommeil
              dailyDoc["scenesCount"]      = state.dailyScenesCount;
              String dailyPayload;
              serializeJson(dailyDoc, dailyPayload);
              MqttManager::publishExtra("communic8/lampe/" + chipId + "/daily", dailyPayload);
              // Reset pour le lendemain
              state.dailySunriseSimulated = false;
              state.dailySunsetSimulated  = false;
              state.dailyActualWakeHour   = -1;
              state.dailyActualSleepHour  = -1;
              state.dailyScenesCount      = 0;
            }
          }
        }
      }

      // Deferred command (startTime sync)
      if (state.hasPendingCommand) {
        struct timeval tvDeferred; gettimeofday(&tvDeferred, NULL);
        int64_t nowMs = (int64_t)tvDeferred.tv_sec * 1000LL + (int64_t)tvDeferred.tv_usec / 1000LL;
        if (nowMs >= state.pendingStartTimeMs) MqttManager::applyPendingCommand();
      }

      // numLeds update (may come from MQTT)
      static uint16_t lastNumLeds = numLeds;
      if (numLeds != lastNumLeds) {
        strip.updateLength(numLeds);
        lastNumLeds = numLeds;
      }
    }

      // Color interpolation — toujours, fonctionne sans WiFi
      // Fin d'alerte : retour à l'état précédent
      AlertManager::update(state, millis());

      auto smoothStep = [](uint8_t& cur, uint8_t target) {
        if (cur == target) return;
        int diff = target - cur;
        int step = diff * 0.1;
        if (step == 0) step = diff > 0 ? 1 : -1;
        cur += step;
      };
      smoothStep(state.currentR, state.targetR);
      smoothStep(state.currentG, state.targetG);
      smoothStep(state.currentB, state.targetB);

      if (state.isSpotifySyncActive) { handleSpotifySync(); return; }

      // Timer management
      if (state.isLiveMode && state.isTimerActive && state.isLampOn) {
        if (millis() - state.liveTimerStart >= state.activeTimerDuration) {
          if (state.timerEndEffect != "") {
            state.currentEffect = state.timerEndEffect;
            state.targetR = state.timerEndColor >> 16;
            state.targetG = (state.timerEndColor >> 8) & 0xFF;
            state.targetB = state.timerEndColor & 0xFF;
            state.isTimerActive = false;
            MqttManager::publishState();
          } else if (state.currentEffect == "timer") {
            state.currentEffect = "strobe";
            state.effectSpeed = 150;
            state.isTimerActive = false;
            state.timerFinished = true;
            state.timerFinishStart = millis();
          } else {
            state.isLampOn = false;
            state.isTimerActive = false;
            state.userHasManualControl = false;
            MqttManager::publishState();
          }
        }
      }

      if (state.isLiveMode && state.timerFinished) {
        if (millis() - state.timerFinishStart >= 10000) {
          state.isLampOn = false;
          state.timerFinished = false;
          state.userHasManualControl = false;
          MqttManager::publishState();
        }
      }

      // On/off transition
      static bool wasLampOn = false;
      static unsigned long transitionStart = 0;
      static bool inTransition = false;
      if (state.isLampOn != wasLampOn) {
        inTransition = true;
        transitionStart = millis();
        wasLampOn = state.isLampOn;
      }
      int litLeds = state.isLampOn ? numLeds : 0;
      if (inTransition) {
        float progress = (float)(millis() - transitionStart) / 250.0f;
        if (progress >= 1.0f) inTransition = false;
        else litLeds = state.isLampOn ? (progress * numLeds) : ((1.0f - progress) * numLeds);
      }

      if (litLeds == 0 && !state.isLampOn && !inTransition) {
        strip.clear(); strip.show();
      } else if (state.isLiveMode || inTransition) {
        {
          uint8_t renderBrightness = state.globalBrightness;
          if (state.isAutoMode) {
            // Variation organique lente — somme de 2 sinus aux périodes incommensurables
            // Cycle ~15 min (900s) + ~22 min (1300s) → résultat jamais périodique
            float t = millis() / 1000.0f;
            float noise = 0.025f * sinf(t / 900.0f) + 0.025f * sinf(t / 1300.0f);
            renderBrightness = (uint8_t)constrain((int)(state.globalBrightness * (1.0f + noise)), 5, 255);
          }
          strip.setBrightness(renderBrightness);
        }

        // Temps écoulé depuis le début de l'effet (synchronisé via UTC si disponible)
        struct timeval tvEff; gettimeofday(&tvEff, NULL);
        int64_t nowUtcMs = (int64_t)tvEff.tv_sec * 1000LL + (int64_t)tvEff.tv_usec / 1000LL;
        unsigned long effectMs = (state.effectOriginMs > 0 && nowUtcMs > state.effectOriginMs)
          ? (unsigned long)(nowUtcMs - state.effectOriginMs)
          : millis();

        static uint16_t rainbowHue = 0;
        float speedMult = state.effectSpeed > 0 ? (state.effectSpeed / 50.0f) : 0.01f;

        if (state.currentEffect == "static") {
          strip.fill(strip.Color(state.currentR, state.currentG, state.currentB));
        } else if (state.currentEffect == "breathe") {
          float val = (exp(sin(effectMs / (1000.0 / speedMult))) - 0.36787944) / 2.35040238;
          strip.fill(strip.Color(val * state.currentR, val * state.currentG, val * state.currentB));
        } else if (state.currentEffect == "pulse") {
          float val = (sin(effectMs / (500.0 / speedMult)) + 1.0) / 2.0;
          if (!state.useDefaultEffectColors && state.numEffectColors > 0) {
            float p = (sin(effectMs / (1000.0 / speedMult)) + 1.0) / 2.0;
            uint32_t c = getWrappedColorForProgress(p, state.effectColors, state.numEffectColors);
            strip.fill(strip.Color((c>>16)&0xFF, (c>>8)&0xFF, c&0xFF));
          } else {
            strip.fill(strip.Color(val*state.currentR, val*state.currentG, val*state.currentB));
          }
        } else if (state.currentEffect == "wave") {
          for (int i = 0; i < numLeds; i++) {
            float wave = (sin((i * 0.3) + (effectMs / (300.0 / speedMult))) + 1.0) / 2.0;
            if (!state.useDefaultEffectColors && state.numEffectColors > 0) {
              float p = (effectMs * speedMult) / 2000.0;
              uint32_t c = getWrappedColorForProgress(p + (i / 10.0), state.effectColors, state.numEffectColors);
              strip.setPixelColor(i, strip.Color(((c>>16)&0xFF)*wave, ((c>>8)&0xFF)*wave, (c&0xFF)*wave));
            } else {
              strip.setPixelColor(i, strip.Color(state.currentR*wave, state.currentG*wave, state.currentB*wave));
            }
          }
        } else if (state.currentEffect == "color_cycle") {
          strip.fill(strip.gamma32(strip.ColorHSV(rainbowHue)));
          rainbowHue += (uint16_t)(256 * speedMult);
        } else if (state.currentEffect == "rainbow") {
          if (!state.useDefaultEffectColors && state.numEffectColors > 0) {
            float p = (effectMs * speedMult) / 5000.0;
            for (int i = 0; i < numLeds; i++)
              strip.setPixelColor(i, getWrappedColorForProgress(p + (i / (float)numLeds), state.effectColors, state.numEffectColors));
          } else {
            for (int i = 0; i < numLeds; i++)
              strip.setPixelColor(i, strip.gamma32(strip.ColorHSV(rainbowHue + (i * 65536L / numLeds))));
            rainbowHue += (uint16_t)(256 * speedMult);
          }
        } else if (state.currentEffect == "chase") {
          int chaseStep = (int)((effectMs / (50.0 / speedMult))) % 3;
          strip.clear();
          for (int i = chaseStep; i < numLeds; i += 3) {
            if (!state.useDefaultEffectColors && state.numEffectColors > 0)
              strip.setPixelColor(i, getWrappedColorForProgress((effectMs * speedMult) / 2000.0, state.effectColors, state.numEffectColors));
            else
              strip.setPixelColor(i, strip.Color(state.currentR, state.currentG, state.currentB));
          }
        } else if (state.currentEffect == "sparkle") {
          for (int i = 0; i < numLeds; i++)
            strip.setPixelColor(i, strip.Color(state.currentR/2, state.currentG/2, state.currentB/2));
          if (random(100) < (50 * speedMult)) {
            int pixel = random(numLeds);
            if (!state.useDefaultEffectColors && state.numEffectColors > 0)
              strip.setPixelColor(pixel, getWrappedColorForProgress(random(100)/100.0, state.effectColors, state.numEffectColors));
            else
              strip.setPixelColor(pixel, strip.Color(255, 255, 255));
          }
        } else if (state.currentEffect == "fire") {
          for (int i = 0; i < numLeds; i++) {
            int flicker = random(0, 50 * speedMult);
            strip.setPixelColor(i, strip.Color(
              max(0, state.currentR - flicker),
              max(0, state.currentG - flicker),
              max(0, state.currentB - flicker)
            ));
          }
        } else if (state.currentEffect == "meteor") {
          int meteorPos = (int)((effectMs / (50.0 / speedMult))) % (numLeds + 15);
          for (int i = 0; i < numLeds; i++) {
            int distance = meteorPos - i;
            if (distance >= 0 && distance < 10) {
              float intensity = pow(1.0f - (distance / 10.0f), 3.0f);
              if (!state.useDefaultEffectColors && state.numEffectColors > 0) {
                uint32_t c = getWrappedColorForProgress((effectMs * speedMult) / 2000.0, state.effectColors, state.numEffectColors);
                strip.setPixelColor(i, strip.Color(((c>>16)&0xFF)*intensity, ((c>>8)&0xFF)*intensity, (c&0xFF)*intensity));
              } else {
                strip.setPixelColor(i, strip.Color(state.currentR*intensity, state.currentG*intensity, state.currentB*intensity));
              }
            } else { strip.setPixelColor(i, 0); }
          }
        } else if (state.currentEffect == "lighthouse") {
          strip.clear();
          float p = (effectMs * speedMult) / 2000.0;
          int wrapOffset = (int)(p * LEDS_PER_WRAP) % LEDS_PER_WRAP;
          for (int i = 0; i < numLeds; i++) {
            if (i % LEDS_PER_WRAP == wrapOffset) {
              if (!state.useDefaultEffectColors && state.numEffectColors > 0)
                strip.setPixelColor(i, getWrappedColorForProgress((float)i/numLeds, state.effectColors, state.numEffectColors));
              else
                strip.setPixelColor(i, strip.Color(state.currentR, state.currentG, state.currentB));
            }
          }
        } else if (state.currentEffect == "barber_pole") {
          strip.clear();
          float p = (effectMs * speedMult) / 2000.0;
          int offset = (int)(p * numLeds);
          for (int i = 0; i < numLeds; i++) {
            int spiralIndex = (i + offset) % (LEDS_PER_WRAP * 2);
            if (spiralIndex < LEDS_PER_WRAP)
              strip.setPixelColor(i, strip.Color(state.currentR, state.currentG, state.currentB));
            else
              strip.setPixelColor(i, (!state.useDefaultEffectColors && state.numEffectColors > 1)
                ? state.effectColors[1] : strip.Color(255, 255, 255));
          }
        } else if (state.currentEffect == "matrix") {
          strip.clear();
          int totalRows = numLeds / LEDS_PER_WRAP;
          for (int i = 0; i < numLeds; i++) {
            int col = i % LEDS_PER_WRAP, row = i / LEDS_PER_WRAP;
            float speed = 1.0 + col * 0.2;
            float dropPos = fmod((effectMs * speedMult * speed / 500.0) + col * 5.3, totalRows + 4.0);
            float distance = dropPos - (totalRows - row);
            if (distance >= 0 && distance < 4) {
              float intensity = pow(1.0f - distance/4.0f, 2.0f);
              if (!state.useDefaultEffectColors && state.numEffectColors > 0) {
                uint32_t c = state.effectColors[col % state.numEffectColors];
                strip.setPixelColor(i, strip.Color(((c>>16)&0xFF)*intensity, ((c>>8)&0xFF)*intensity, (c&0xFF)*intensity));
              } else {
                strip.setPixelColor(i, strip.Color(state.currentR*intensity, state.currentG*intensity, state.currentB*intensity));
              }
            }
          }
        } else if (state.currentEffect == "dna") {
          strip.clear();
          float p = (effectMs * speedMult) / 2000.0;
          int o1 = (int)(p * LEDS_PER_WRAP) % LEDS_PER_WRAP;
          int o2 = (o1 + LEDS_PER_WRAP/2) % LEDS_PER_WRAP;
          for (int i = 0; i < numLeds; i++) {
            if (i % LEDS_PER_WRAP == o1)
              strip.setPixelColor(i, strip.Color(state.currentR, state.currentG, state.currentB));
            else if (i % LEDS_PER_WRAP == o2)
              strip.setPixelColor(i, (!state.useDefaultEffectColors && state.numEffectColors > 1)
                ? state.effectColors[1] : strip.Color(255, 255, 255));
          }
        } else if (state.currentEffect == "strobe") {
          (((effectMs * (int)speedMult) / 100) % 2 == 0)
            ? strip.fill(strip.Color(state.currentR, state.currentG, state.currentB))
            : strip.clear();
        } else if (state.currentEffect == "police") {
          int cycle = ((effectMs * (int)speedMult) / 200) % 2;
          for (int i = 0; i < numLeds; i++)
            strip.setPixelColor(i, i < numLeds/2
              ? (cycle == 0 ? strip.Color(255,0,0) : strip.Color(0,0,0))
              : (cycle == 1 ? strip.Color(0,0,255) : strip.Color(0,0,0)));
        } else if (state.currentEffect == "scanner") {
          strip.clear();
          float p = (sin(effectMs / (500.0 / speedMult)) + 1.0) / 2.0;
          int pos = p * (numLeds - 1);
          strip.setPixelColor(pos, strip.Color(state.currentR, state.currentG, state.currentB));
          if (pos > 0) strip.setPixelColor(pos-1, strip.Color(state.currentR/4, state.currentG/4, state.currentB/4));
          if (pos < numLeds-1) strip.setPixelColor(pos+1, strip.Color(state.currentR/4, state.currentG/4, state.currentB/4));
        } else if (state.currentEffect == "twinkle") {
          strip.fill(strip.Color(state.currentR/8, state.currentG/8, state.currentB/8));
          int density = 3 + (int)(2 * speedMult);
          for (int i = 0; i < density; i++)
            strip.setPixelColor(random(numLeds), strip.Color(state.currentR, state.currentG, state.currentB));
        } else if (state.currentEffect == "timer") {
          float progress = state.activeTimerDuration > 0
            ? (float)(millis() - state.liveTimerStart) / state.activeTimerDuration : 0.0f;
          if (progress > 1.0f) progress = 1.0f;
          int ledsToLight = progress * numLeds;
          strip.clear();
          for (int i = 0; i < ledsToLight; i++)
            strip.setPixelColor(i, strip.Color(state.currentR, state.currentG, state.currentB));
        } else if (state.currentEffect == "nightlight") {
          strip.fill(strip.Color(state.currentR/4, state.currentG/4, state.currentB/4));
        } else if (state.currentEffect == "sunrise") {
          float progress = state.sunriseDurationMillis > 0
            ? (float)(millis() - state.sunriseStartMs) / state.sunriseDurationMillis : 0.0f;
          progress = constrain(progress, 0.0f, 1.0f);
          float bs = pow(progress, 2.0f) * (state.globalBrightness / 255.0f);
          strip.setBrightness(255);
          strip.fill(getSmoothColorForProgress(progress, wakeUpColors, 7, bs));
        } else if (state.currentEffect == "sunset") {
          float progress = state.sunsetDurationMillis > 0
            ? (float)(millis() - state.sunsetStartMs) / state.sunsetDurationMillis : 0.0f;
          progress = constrain(progress, 0.0f, 1.0f);
          float bs = pow(1.0f - progress, 2.0f) * (state.globalBrightness / 255.0f);
          strip.setBrightness(255);
          strip.fill(getSmoothColorForProgress(progress, sleepColors, 7, bs));
        }

        // Transition mask
        for (int i = litLeds; i < numLeds; i++) strip.setPixelColor(i, 0);
        strip.show();
      }
  }
}
