#pragma once
#include <Arduino.h>

struct DayConfig {
  bool isActive;
  uint8_t wakeUpHour;
  uint8_t wakeUpMinute;
  uint8_t sleepHour;
  uint8_t sleepMinute;
  uint8_t fadeWakeUp;
  uint8_t fadeSleep;
};

struct OneTimeSchedule {
  bool activeWake;
  uint8_t wakeHour;
  uint8_t wakeMinute;
  uint8_t fadeWake;
  bool activeSleep;
  uint8_t sleepHour;
  uint8_t sleepMinute;
  uint8_t fadeSleep;
};

struct GroupConfig {
  String groups[10];
  int numGroups = 0;
};

struct LampState {
  bool isLampOn = false;
  bool isLiveMode = false;
  bool userHasManualControl = false;

  uint8_t currentR = 255, currentG = 140, currentB = 0;
  uint8_t targetR = 255, targetG = 140, targetB = 0;
  uint8_t globalBrightness = 255;

  String currentEffect = "static";
  uint8_t effectSpeed = 50;
  bool useDefaultEffectColors = true;
  uint32_t effectColors[10] = {};
  int numEffectColors = 0;

  unsigned long liveTimerStart = 0;
  unsigned long activeTimerDuration = 0;
  bool isTimerActive = false;
  bool timerFinished = false;
  unsigned long timerFinishStart = 0;
  String timerEndEffect = "";
  uint32_t timerEndColor = 0;

  unsigned long sunriseStartMs = 0;
  unsigned long sunriseDurationMillis = 0;
  unsigned long sunsetStartMs = 0;
  unsigned long sunsetDurationMillis = 0;
  float sunsetStartBs = 1.0f;           // Luminosité normalisée au démarrage (0.0–1.0)
  bool sunsetPreRise = false;            // Phase de montée douce avant le fondu
  unsigned long sunsetPreRiseEndMs = 0;
  float sunsetPreRiseFromBs = 0.0f;     // Luminosité au début de la montée

  bool isSpotifySyncActive = false;
  int64_t spotifyBeats[50] = {};
  int spotifyBeatsCount = 0;
  int currentSpotifyBeatIndex = 0;

  // Deferred synchronized command (startTime sync)
  bool hasPendingCommand = false;
  int64_t pendingStartTimeMs = 0;
  String pendingPayload = "";

  bool pendingStatePublish = false;
  unsigned long lastPendingPublishTime = 0;

  int64_t effectOriginMs = 0;  // UTC ms quand l'effet a commencé (pour sync groupe)

};
