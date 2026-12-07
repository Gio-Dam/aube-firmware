#include "scheduler.h"
#include <NTPClient.h>
#include <WiFiUDP.h>
#include <time.h>

namespace Scheduler {

static WiFiUDP ntpUDP;
static NTPClient timeClient(ntpUDP, "pool.ntp.org", 0, 60000);
static bool s_initialized = false;
static int s_lastTriggeredMinute = -1;

void setup() {
  configTime(0, 0, "pool.ntp.org", "time.nist.gov");
  setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
  tzset();
  timeClient.begin();
  s_initialized = true;
}

void update() {
  if (s_initialized) timeClient.update();
}

void check(LampState& state,
           DayConfig* weeklySchedules,
           OneTimeSchedule& oneTime,
           const String* exceptions, int numExceptions,
           std::function<void()> onStateChange) {
  if (!s_initialized) return;

  time_t epochTime = timeClient.getEpochTime();
  if (epochTime < 100000) return;

  struct tm* ptm = localtime(&epochTime);
  int currentTotalMinutes = ptm->tm_hour * 60 + ptm->tm_min;

  if (s_lastTriggeredMinute == currentTotalMinutes) return;

  char dateStr[11];
  snprintf(dateStr, sizeof(dateStr), "%04d-%02d-%02d",
           ptm->tm_year + 1900, ptm->tm_mon + 1, ptm->tm_mday);

  for (int i = 0; i < numExceptions; i++) {
    if (exceptions[i] == String(dateStr)) {
      s_lastTriggeredMinute = currentTotalMinutes;
      return;
    }
  }

  DayConfig today = weeklySchedules[ptm->tm_wday];
  if (!today.isActive) { s_lastTriggeredMinute = currentTotalMinutes; return; }

  int dawnStart = (today.wakeUpHour * 60 + today.wakeUpMinute) - today.fadeWakeUp;
  if (dawnStart < 0) dawnStart += 1440;
  int sleepStart = (today.sleepHour * 60 + today.sleepMinute) - today.fadeSleep;
  if (sleepStart < 0) sleepStart += 1440;

  bool oneTimeWakeTriggered = false;
  if (oneTime.activeWake) {
    int otDawnStart = (oneTime.wakeHour * 60 + oneTime.wakeMinute) - oneTime.fadeWake;
    if (otDawnStart < 0) otDawnStart += 1440;
    if (currentTotalMinutes == otDawnStart && !state.isLampOn && !state.userHasManualControl) {
      state.currentEffect = "sunrise";
      state.sunriseDurationMillis = (unsigned long)oneTime.fadeWake * 60000UL;
      state.sunriseStartMs = millis();
      state.isLiveMode = true;
      state.isLampOn = true;
      oneTime.activeWake = false;
      oneTimeWakeTriggered = true;
      onStateChange();
    }
  }

  bool oneTimeSleepTriggered = false;
  if (oneTime.activeSleep) {
    int otSleepStart = (oneTime.sleepHour * 60 + oneTime.sleepMinute) - oneTime.fadeSleep;
    if (otSleepStart < 0) otSleepStart += 1440;
    if (currentTotalMinutes == otSleepStart && state.isLampOn && !state.userHasManualControl) {
      state.currentEffect = "sunset";
      state.sunsetDurationMillis = (unsigned long)oneTime.fadeSleep * 60000UL;
      state.sunsetStartMs = millis();
      state.isLiveMode = true;
      state.isLampOn = true;
      oneTime.activeSleep = false;
      oneTimeSleepTriggered = true;
      onStateChange();
    }
  }

  if (!oneTimeWakeTriggered && currentTotalMinutes == dawnStart &&
      !state.isLampOn && !state.userHasManualControl) {
    state.currentEffect = "sunrise";
    state.sunriseDurationMillis = (unsigned long)today.fadeWakeUp * 60000UL;
    state.sunriseStartMs = millis();
    state.isLiveMode = true;
    state.isLampOn = true;
    onStateChange();
  } else if (!oneTimeSleepTriggered && currentTotalMinutes == sleepStart &&
             state.isLampOn && !state.userHasManualControl) {
    state.currentEffect = "sunset";
    state.sunsetDurationMillis = (unsigned long)today.fadeSleep * 60000UL;
    state.sunsetStartMs = millis();
    state.isLiveMode = true;
    state.isLampOn = true;
    onStateChange();
  } else {
    int sleepTotal = today.sleepHour * 60 + today.sleepMinute;
    int otSleepTotal = oneTime.sleepHour * 60 + oneTime.sleepMinute;
    bool isExtinctionTime = (oneTime.activeSleep && currentTotalMinutes == otSleepTotal) ||
                            (!oneTime.activeSleep && currentTotalMinutes == sleepTotal);
    if (isExtinctionTime && state.isLampOn && !state.userHasManualControl) {
      state.isLampOn = false;
      onStateChange();
    }
  }

  s_lastTriggeredMinute = currentTotalMinutes;
}

} // namespace Scheduler
