#include "mqtt_manager.h"
#include "nvs_manager.h"
#include "alert_manager.h"
#include <WiFi.h>
#include <PubSubClient.h>
#include <ArduinoJson.h>
#include <time.h>

namespace MqttManager {

// --- Static state ---
static WiFiClient s_wifiClient;
static PubSubClient s_client(s_wifiClient);

static String s_chipId;
static String s_version;
static String s_model;
static String s_topicConfig;
static String s_topicState;
static String s_topicStatus;
static String s_topicSpotify;
static String s_mqttClientId;
static const char* s_user = nullptr;
static const char* s_pass = nullptr;
static unsigned long s_lastReconnectAttempt = 0;

static LampState*       s_state = nullptr;
static DayConfig*       s_weeklySchedules = nullptr;
static OneTimeSchedule* s_oneTime = nullptr;
static String*          s_exceptions = nullptr;
static int*             s_numExceptions = nullptr;
static uint16_t*        s_numLeds = nullptr;
static GroupConfig*     s_groupConfig = nullptr;
static const char**     s_supportedEffects = nullptr;
static int              s_numSupportedEffects = 0;

static String s_topicLog;
static String s_claimToken;
static std::function<void()> s_onCheckForUpdates;
static std::function<void()> s_onRestart;
static std::function<void()> s_onForgetWifi;
static std::function<void(const char*, byte*, unsigned int)> s_customCallback = nullptr;
static String s_extraTopics[5];
static int    s_numExtraTopics = 0;

// --- Helpers ---

static bool isEffectSupported(const String& effect) {
  for (int i = 0; i < s_numSupportedEffects; i++) {
    if (effect == s_supportedEffects[i]) return true;
  }
  return false;
}

// Algorithme de Tanner Helland — Kelvin (1000–10000) vers RGB
static void kelvinToRgb(int kelvin, uint8_t& r, uint8_t& g, uint8_t& b) {
  float temp = constrain(kelvin, 1000, 10000) / 100.0f;

  // Rouge
  if (temp <= 66.0f) {
    r = 255;
  } else {
    float rv = 329.698727446f * powf(temp - 60.0f, -0.1332047592f);
    r = (uint8_t)constrain((int)rv, 0, 255);
  }

  // Vert
  if (temp <= 66.0f) {
    float gv = 99.4708025861f * logf(temp) - 161.1195681661f;
    g = (uint8_t)constrain((int)gv, 0, 255);
  } else {
    float gv = 288.1221695283f * powf(temp - 60.0f, -0.0755148492f);
    g = (uint8_t)constrain((int)gv, 0, 255);
  }

  // Bleu
  if (temp >= 66.0f) {
    b = 255;
  } else if (temp <= 19.0f) {
    b = 0;
  } else {
    float bv = 138.5177312231f * logf(temp - 10.0f) - 305.0447927307f;
    b = (uint8_t)constrain((int)bv, 0, 255);
  }
}

static void applyAutoRecipe(const JsonDocument& doc) {
  LampState& st = *s_state;
  AlertManager::end(st);

  st.isAutoMode             = true;
  st.isLiveMode             = true;
  st.isLampOn               = true;
  st.userHasManualControl   = false;
  st.isSpotifySyncActive    = false;
  st.isTimerActive          = false;
  st.timerFinished          = false;

  // Kelvin → RGB
  int kelvin = doc["kelvin_target"] | 4000;
  uint8_t r, g, b;
  kelvinToRgb(kelvin, r, g, b);

  // Priorité à color_primary si présent (hex #RRGGBB)
  if (doc["color_primary"].is<const char*>()) {
    const char* hex = doc["color_primary"].as<const char*>();
    if (hex && strlen(hex) == 7 && hex[0] == '#') {
      char rStr[3] = {hex[1], hex[2], '\0'};
      char gStr[3] = {hex[3], hex[4], '\0'};
      char bStr[3] = {hex[5], hex[6], '\0'};
      r = (uint8_t)strtol(rStr, nullptr, 16);
      g = (uint8_t)strtol(gStr, nullptr, 16);
      b = (uint8_t)strtol(bStr, nullptr, 16);
    }
  }
  st.targetR = r;
  st.targetG = g;
  st.targetB = b;

  // Saturation (1.0 = pur, 0.0 = gris)
  float sat = doc["saturation"] | 1.0f;
  sat = constrain(sat, 0.0f, 1.0f);
  if (sat < 0.99f) {
    int gray = (st.targetR + st.targetG + st.targetB) / 3;
    st.targetR = (uint8_t)constrain((int)(gray + ((int)st.targetR - gray) * sat), 0, 255);
    st.targetG = (uint8_t)constrain((int)(gray + ((int)st.targetG - gray) * sat), 0, 255);
    st.targetB = (uint8_t)constrain((int)(gray + ((int)st.targetB - gray) * sat), 0, 255);
  }

  // Intensité → brightness (0-100 → 5-255)
  int intensity = doc["intensity_target"] | 50;
  st.globalBrightness = (uint8_t)constrain((intensity * 255) / 100, 5, 255);

  // Effet
  if (doc["effect"].is<const char*>()) {
    String eff = doc["effect"].as<const char*>();
    if (isEffectSupported(eff)) st.currentEffect = eff;
    else                        st.currentEffect = "static";
  } else {
    st.currentEffect = "static";
  }

  // Vitesse
  int speed = doc["speed"] | 30;
  st.effectSpeed = (uint8_t)constrain(speed, 1, 100);

  // Phase
  if (doc["phase"].is<const char*>()) st.autoPhase = doc["phase"].as<const char*>();

  // Tracking pour rapport journalier
  if (st.autoPhase == "sunrise") st.dailySunriseSimulated = true;
  if (st.autoPhase == "sunset")  st.dailySunsetSimulated  = true;
  st.dailyScenesCount++;

  // Heure de lever réelle = première recette hors nuit
  if (st.dailyActualWakeHour < 0 && st.autoPhase != "night" && st.autoPhase != "pre_dawn") {
    struct timeval tvWake;
    gettimeofday(&tvWake, NULL);
    struct tm tmWake;
    gmtime_r(&tvWake.tv_sec, &tmWake);
    st.dailyActualWakeHour = (int8_t)tmWake.tm_hour;
  }

  // Heure de coucher réelle = première recette pre_sleep ou night
  if (st.dailyActualSleepHour < 0 &&
      (st.autoPhase == "pre_sleep" || st.autoPhase == "night")) {
    struct timeval tvSleep;
    gettimeofday(&tvSleep, NULL);
    struct tm tmSleep;
    gmtime_r(&tvSleep.tv_sec, &tmSleep);
    st.dailyActualSleepHour = (int8_t)tmSleep.tm_hour;
  }

  // Ancrage temporel de l'effet
  struct timeval tvOrigin;
  gettimeofday(&tvOrigin, NULL);
  st.effectOriginMs = (int64_t)tvOrigin.tv_sec * 1000LL + (int64_t)tvOrigin.tv_usec / 1000LL;
}

static void applyLiveDoc(const JsonDocument& doc) {
  LampState& st = *s_state;
  if (doc["state"].is<String>()) {
    st.isLampOn = (doc["state"].as<String>() == "ON");
    if (!st.isLampOn) { st.isTimerActive = false; st.userHasManualControl = false; }
  }
  if (doc["brightness"].is<int>())             st.globalBrightness = doc["brightness"];
  if (doc["effectSpeed"].is<int>())            st.effectSpeed = doc["effectSpeed"];
  if (doc["useDefaultEffectColors"].is<bool>()) st.useDefaultEffectColors = doc["useDefaultEffectColors"];

  if (doc["effectColors"].is<JsonArrayConst>()) {
    JsonArrayConst arr = doc["effectColors"].as<JsonArrayConst>();
    st.numEffectColors = 0;
    for (JsonVariantConst v : arr) {
      if (st.numEffectColors < 10) {
        String hex = v.as<String>();
        if (hex.startsWith("#")) st.effectColors[st.numEffectColors++] = strtol(&hex[1], NULL, 16);
      }
    }
  }

  if (doc["color"].is<String>()) {
    String hex = doc["color"].as<String>();
    if (hex.startsWith("#") && hex.length() == 7) {
      long n = strtol(&hex[1], NULL, 16);
      st.targetR = n >> 16; st.targetG = (n >> 8) & 0xFF; st.targetB = n & 0xFF;
    }
  }

  if (doc["effect"].is<String>()) {
    String eff = doc["effect"].as<String>();
    if (isEffectSupported(eff)) {
      st.currentEffect = eff;
      if (eff == "sunrise") {
        st.sunriseDurationMillis = (doc["fadeWakeUp"].is<int>() ? (unsigned long)(int)doc["fadeWakeUp"] : 30) * 60000UL;
        st.sunriseStartMs = millis();
      } else if (eff == "sunset") {
        st.sunsetDurationMillis = (doc["fadeSleep"].is<int>() ? (unsigned long)(int)doc["fadeSleep"] : 30) * 60000UL;
        st.sunsetStartMs = millis();
      }
    }
    // Effect non supporté → ignoré silencieusement
  }

  if (doc["timer"].is<int>()) {
    int t = doc["timer"];
    if (t > 0) { st.activeTimerDuration = t * 60000UL; st.liveTimerStart = millis(); st.isTimerActive = true; }
    else st.isTimerActive = false;
  }

  if (doc["duration"].is<int>()) {
    int d = doc["duration"];
    if (d > 0) { st.activeTimerDuration = d * 1000UL; st.liveTimerStart = millis(); st.isTimerActive = true; }
    else st.isTimerActive = false;
  }

  st.timerEndEffect = doc["timerEndEffect"] | String("");
  if (doc["timerEndColor"].is<String>()) {
    String hex = doc["timerEndColor"].as<String>();
    if (hex.startsWith("#") && hex.length() == 7) st.timerEndColor = strtol(&hex[1], NULL, 16);
  } else { st.timerEndColor = 0; }

  // Ancrer la phase de l'effet sur l'heure UTC actuelle
  struct timeval tvOrigin;
  gettimeofday(&tvOrigin, NULL);
  st.effectOriginMs = (int64_t)tvOrigin.tv_sec * 1000LL + (int64_t)tvOrigin.tv_usec / 1000LL;
}

// --- MQTT Callback ---
static void mqttCallback(char* topic, byte* payload, unsigned int length) {
  // Extra topics (pairing, etc.) — traités avant le pipeline standard
  for (int i = 0; i < s_numExtraTopics; i++) {
    if (strcmp(topic, s_extraTopics[i].c_str()) == 0) {
      if (s_customCallback) s_customCallback(topic, payload, length);
      return;
    }
  }

  // Spotify
  if (strcmp(topic, s_topicSpotify.c_str()) == 0) {
    JsonDocument doc;
    if (!deserializeJson(doc, payload, length)) {
      LampState& st = *s_state;
      if (doc["beats"].is<JsonArray>()) {
        AlertManager::end(st);
        st.isSpotifySyncActive = true; st.isLiveMode = true; st.isLampOn = true;
        JsonArray arr = doc["beats"].as<JsonArray>();
        st.spotifyBeatsCount = 0; st.currentSpotifyBeatIndex = 0;
        for (JsonVariant v : arr)
          if (st.spotifyBeatsCount < 50) st.spotifyBeats[st.spotifyBeatsCount++] = v.as<int64_t>();
      } else if (doc["action"] == "stop") {
        st.isSpotifySyncActive = false;
      }
    }
    return;
  }

  JsonDocument doc;
  if (deserializeJson(doc, payload, length)) { Serial.println("Erreur JSON MQTT"); return; }

  // Mise à jour des groupes
  if (doc["groups"].is<JsonArray>()) {
    GroupConfig newConfig;
    JsonArray arr = doc["groups"].as<JsonArray>();
    for (JsonVariant v : arr)
      if (newConfig.numGroups < 10) newConfig.groups[newConfig.numGroups++] = v.as<String>();
    updateGroupSubscriptions(newConfig);
    *s_groupConfig = newConfig;
    NvsManager::saveGroups(s_groupConfig->groups, s_groupConfig->numGroups);
    return;
  }

  // One-time schedule
  if (doc["oneTime"].is<JsonObject>()) {
    JsonObject ot = doc["oneTime"];
    if (ot["activeWake"].is<bool>())   s_oneTime->activeWake  = ot["activeWake"];
    if (ot["wakeHour"].is<int>())      s_oneTime->wakeHour    = ot["wakeHour"];
    if (ot["wakeMinute"].is<int>())    s_oneTime->wakeMinute  = ot["wakeMinute"];
    if (ot["fadeWake"].is<int>())      s_oneTime->fadeWake    = ot["fadeWake"];
    if (ot["activeSleep"].is<bool>())  s_oneTime->activeSleep = ot["activeSleep"];
    if (ot["sleepHour"].is<int>())     s_oneTime->sleepHour   = ot["sleepHour"];
    if (ot["sleepMinute"].is<int>())   s_oneTime->sleepMinute = ot["sleepMinute"];
    if (ot["fadeSleep"].is<int>())     s_oneTime->fadeSleep   = ot["fadeSleep"];
    return;
  }

  // numLeds
  if (doc["numLeds"].is<int>()) {
    uint16_t n = (uint16_t)(int)doc["numLeds"];
    if (n > 0 && n != *s_numLeds) { *s_numLeds = n; NvsManager::saveNumLeds(n); }
  }

  String action = doc["action"] | "";

  if (action == "update")      { s_onCheckForUpdates(); return; }
  if (action == "restart")     { delay(500); s_onRestart(); return; }
  if (action == "forget_wifi") { s_onForgetWifi(); return; }

  if (action == "live") {
    // Alerte temporaire : l'état actuel est mémorisé puis rétabli à la fin.
    // Toute autre commande met fin à l'alerte en cours.
    const bool isAlert = doc["alert"] | false;
    if (isAlert) {
      int seconds = doc["duration"] | 0;
      AlertManager::begin(*s_state, millis(), seconds > 0 ? seconds * 1000UL : 0);
    } else {
      AlertManager::end(*s_state);
    }

    s_state->isLiveMode = true;
    s_state->timerFinished = false;
    s_state->userHasManualControl = true;

    // Synchronisation différée
    if (doc["startTime"].is<JsonVariant>()) {
      int64_t startTime = doc["startTime"].as<int64_t>();
      struct timeval tv;
      gettimeofday(&tv, NULL);
      int64_t nowMs = (int64_t)tv.tv_sec * 1000LL + (int64_t)tv.tv_usec / 1000LL;
      int64_t diff = startTime - nowMs;

      if (diff > 0 && diff <= 5000) {
        s_state->hasPendingCommand = true;
        s_state->pendingStartTimeMs = startTime;
        s_state->pendingPayload = String((char*)payload, length);
        Serial.printf("Commande en attente: T+%lldms\n", diff);
        return;
      }
    }

    applyLiveDoc(doc);
    // La fin de l'alerte est gérée par AlertManager, pas par la minuterie
    if (isAlert) s_state->isTimerActive = false;
    s_state->pendingStatePublish = true;

  } else if (action == "auto_recipe") {
    applyAutoRecipe(doc);
    s_state->pendingStatePublish = true;
    return;

  } else {
    // Alarm config
    AlertManager::end(*s_state);
    s_state->isLiveMode = false;
    s_state->timerFinished = false;

    if (doc["schedules"].is<JsonArray>()) {
      JsonArray arr = doc["schedules"].as<JsonArray>();
      for (JsonVariant v : arr) {
        int day = v["day"] | -1;
        if (day >= 0 && day <= 6) {
          s_weeklySchedules[day].isActive     = v["isActive"]     | false;
          s_weeklySchedules[day].wakeUpHour   = v["wakeUpHour"]   | 7;
          s_weeklySchedules[day].wakeUpMinute = v["wakeUpMinute"] | 0;
          s_weeklySchedules[day].sleepHour    = v["sleepHour"]    | 22;
          s_weeklySchedules[day].sleepMinute  = v["sleepMinute"]  | 0;
          s_weeklySchedules[day].fadeWakeUp   = v["fadeWakeUp"]   | 30;
          s_weeklySchedules[day].fadeSleep    = v["fadeSleep"]    | 30;
        }
      }
      NvsManager::saveSchedules(s_weeklySchedules, 7);
    }

    if (doc["exceptions"].is<JsonArray>()) {
      JsonArray arr = doc["exceptions"].as<JsonArray>();
      *s_numExceptions = 0;
      for (JsonVariant v : arr)
        if (*s_numExceptions < 10) s_exceptions[(*s_numExceptions)++] = v.as<String>();
      NvsManager::saveExceptions(s_exceptions, *s_numExceptions);
    }
  }
}

// --- Public API ---

void setup(const Config& cfg, const String& chipId,
           const String& version, const String& model,
           const String& claimToken,
           LampState& state,
           DayConfig* weeklySchedules, OneTimeSchedule& oneTime,
           String* exceptions, int& numExceptions,
           uint16_t& numLeds, GroupConfig& groupConfig,
           const char** supportedEffects, int numSupportedEffects,
           std::function<void()> onCheckForUpdates,
           std::function<void()> onRestart,
           std::function<void()> onForgetWifi) {
  s_chipId          = chipId;
  s_version         = version;
  s_model           = model;
  s_claimToken      = claimToken;
  s_topicConfig     = "communic8/lampe/" + chipId + "/config";
  s_topicState      = "communic8/lampe/" + chipId + "/state";
  s_topicStatus     = "communic8/lampe/" + chipId + "/status";
  s_topicSpotify    = "communic8/lampe/" + chipId + "/spotify";
  s_topicLog        = "communic8/lampe/" + chipId + "/log";
  s_mqttClientId    = "COMMUNIC8-" + chipId;
  s_user = cfg.user; s_pass = cfg.password;

  s_state              = &state;
  s_weeklySchedules    = weeklySchedules;
  s_oneTime            = &oneTime;
  s_exceptions         = exceptions;
  s_numExceptions      = &numExceptions;
  s_numLeds            = &numLeds;
  s_groupConfig        = &groupConfig;
  s_supportedEffects   = supportedEffects;
  s_numSupportedEffects = numSupportedEffects;
  s_onCheckForUpdates  = onCheckForUpdates;
  s_onRestart          = onRestart;
  s_onForgetWifi       = onForgetWifi;

  s_client.setServer(cfg.server, cfg.port);
  s_client.setCallback(mqttCallback);
  s_client.setBufferSize(cfg.bufferSize);
}

void maintain() {
  if (s_client.connected()) {
    // Heartbeat toutes les 5 min pour permettre la détection de déconnexion côté serveur
    static unsigned long s_lastHeartbeat = 0;
    unsigned long now = millis();
    if (now - s_lastHeartbeat >= 300000UL) {
      s_lastHeartbeat = now;
      JsonDocument doc;
      doc["status"] = "online";
      String out;
      serializeJson(doc, out);
      s_client.publish(s_topicStatus.c_str(), out.c_str(), true);
    }
    return;
  }
  unsigned long now = millis();
  if (now - s_lastReconnectAttempt < 5000) return;
  s_lastReconnectAttempt = now;

  Serial.print("Connexion MQTT...");
  String lwt = "{\"status\":\"offline\"}";
  if (s_client.connect(s_mqttClientId.c_str(), s_user, s_pass,
                        s_topicStatus.c_str(), 1, true, lwt.c_str())) {
    Serial.println("OK");
    s_client.subscribe(s_topicConfig.c_str());
    s_client.subscribe(s_topicSpotify.c_str());
    for (int i = 0; i < s_groupConfig->numGroups; i++) {
      String t = "communic8/groupe/" + s_groupConfig->groups[i] + "/config";
      s_client.subscribe(t.c_str());
    }
    for (int i = 0; i < s_numExtraTopics; i++) {
      s_client.subscribe(s_extraTopics[i].c_str());
    }
    s_lastReconnectAttempt = 0;
    publishState();
    publishStatus(s_version, s_model, WiFi.RSSI(), s_claimToken,
                  s_supportedEffects, s_numSupportedEffects);
  } else {
    Serial.printf("échec rc=%d\n", s_client.state());
  }
}

void processLoop() { s_client.loop(); }

bool isConnected() { return s_client.connected(); }

void publishState() {
  if (!s_client.connected() || !s_state) return;
  JsonDocument doc;
  doc["state"]      = s_state->isLampOn ? "ON" : "OFF";
  doc["brightness"] = s_state->globalBrightness;
  char hex[8];
  snprintf(hex, sizeof(hex), "#%02x%02x%02x", s_state->targetR, s_state->targetG, s_state->targetB);
  doc["color"]  = String(hex);
  doc["effect"] = s_state->currentEffect;
  if (s_state->isTimerActive) {
    long remaining = s_state->activeTimerDuration - (millis() - s_state->liveTimerStart);
    doc["timer"] = remaining > 0 ? (remaining / 60000) + 1 : 0;
  } else { doc["timer"] = 0; }
  String out; serializeJson(doc, out);
  s_client.publish(s_topicState.c_str(), out.c_str(), true);
}

void publishStatus(const String& version, const String& model,
                   int rssi, const String& claimToken,
                   const char** effects, int numEffects) {
  if (!s_client.connected()) return;
  JsonDocument doc;
  doc["version"] = version;
  doc["model"]   = model;
  doc["status"]  = "online";
  doc["rssi"]    = rssi;
  if (claimToken.length() > 0) doc["claimToken"] = claimToken;
  JsonArray arr = doc["effects"].to<JsonArray>();
  for (int i = 0; i < numEffects; i++) arr.add(effects[i]);
  String out; serializeJson(doc, out);
  s_client.publish(s_topicStatus.c_str(), out.c_str(), true);
}

void publishOtaProgress(int percent) {
  if (!s_client.connected()) return;
  JsonDocument doc;
  doc["state"]    = "UPDATING";
  doc["progress"] = percent;
  String out; serializeJson(doc, out);
  s_client.publish(s_topicState.c_str(), out.c_str(), true);
}

void log(const String& msg) {
  Serial.println(msg);
  if (s_client.connected() && s_chipId.length() > 0) {
    s_client.publish(s_topicLog.c_str(), msg.c_str());
  }
}

void applyPendingCommand() {
  if (!s_state || s_state->pendingPayload.length() == 0) return;
  JsonDocument doc;
  if (deserializeJson(doc, s_state->pendingPayload)) return;
  applyLiveDoc(doc);
  // La commande a été appliquée exactement à pendingStartTimeMs → utiliser ce timestamp comme origine
  s_state->effectOriginMs = s_state->pendingStartTimeMs;
  s_state->hasPendingCommand = false;
  s_state->pendingPayload = "";
  s_state->pendingStatePublish = true;
}

void updateGroupSubscriptions(const GroupConfig& newConfig) {
  if (!s_client.connected() || !s_groupConfig) return;
  // Désabonnement des anciens groupes absents du nouveau config
  for (int i = 0; i < s_groupConfig->numGroups; i++) {
    bool found = false;
    for (int j = 0; j < newConfig.numGroups; j++) {
      if (s_groupConfig->groups[i] == newConfig.groups[j]) { found = true; break; }
    }
    if (!found) {
      String t = "communic8/groupe/" + s_groupConfig->groups[i] + "/config";
      s_client.unsubscribe(t.c_str());
      Serial.println("Désabonné groupe: " + s_groupConfig->groups[i]);
    }
  }
  // Abonnement aux nouveaux groupes (seulement ceux pas déjà abonnés)
  for (int i = 0; i < newConfig.numGroups; i++) {
    bool alreadySubscribed = false;
    for (int j = 0; j < s_groupConfig->numGroups; j++) {
      if (newConfig.groups[i] == s_groupConfig->groups[j]) { alreadySubscribed = true; break; }
    }
    if (!alreadySubscribed) {
      String t = "communic8/groupe/" + newConfig.groups[i] + "/config";
      s_client.subscribe(t.c_str());
      Serial.println("Abonné groupe: " + newConfig.groups[i]);
    }
  }
}

void setCustomTopicCallback(std::function<void(const char*, byte*, unsigned int)> cb) {
  s_customCallback = cb;
}

void subscribeExtra(const String& topic) {
  for (int i = 0; i < s_numExtraTopics; i++)
    if (s_extraTopics[i] == topic) return;
  if (s_numExtraTopics < 5) {
    s_extraTopics[s_numExtraTopics++] = topic;
    if (s_client.connected()) s_client.subscribe(topic.c_str());
  } else {
    Serial.println("[MqttManager] subscribeExtra: cap (5) reached, topic not subscribed: " + topic);
  }
}

void unsubscribeExtra(const String& topic) {
  for (int i = 0; i < s_numExtraTopics; i++) {
    if (s_extraTopics[i] == topic) {
      if (s_client.connected()) s_client.unsubscribe(topic.c_str());
      for (int j = i; j < s_numExtraTopics - 1; j++)
        s_extraTopics[j] = s_extraTopics[j + 1];
      s_numExtraTopics--;
      s_extraTopics[s_numExtraTopics] = String();  // release heap copy of removed slot
      return;
    }
  }
}

void publishExtra(const String& topic, const String& payload) {
  if (s_client.connected())
    s_client.publish(topic.c_str(), payload.c_str());
}

} // namespace MqttManager
