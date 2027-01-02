#include "scheduler.h"
#include "alert_manager.h"
#include <time.h>

namespace Scheduler {

static const time_t MIN_VALID_EPOCH = 100000;
static constexpr unsigned long MS_PER_MINUTE = 60000UL;

static bool s_initialized = false;
static int s_lastTriggeredMinute = -1;

void setup() {
  configTime(0, 0, "pool.ntp.org", "time.nist.gov");
  setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
  tzset();
}

void update() {
}

void check(LampState& state,
           DayConfig* weeklySchedules,
           OneTimeSchedule& oneTime,
           const String* exceptions, int numExceptions,
           std::function<void()> onStateChange) {
  time_t epochTime = time(nullptr);
  if (epochTime < MIN_VALID_EPOCH) return;
  if (!s_initialized) s_initialized = true;

  struct tm timeinfo;
  localtime_r(&epochTime, &timeinfo);
  struct tm* ptm = &timeinfo;
  int currentTotalMinutes = ptm->tm_hour * 60 + ptm->tm_min;

  if (s_lastTriggeredMinute == currentTotalMinutes) return;

  char dateStr[11];
  snprintf(dateStr, sizeof(dateStr), "%04d-%02d-%02d",
           ptm->tm_year + 1900, ptm->tm_mon + 1, ptm->tm_mday);

  for (int i = 0; i < numExceptions; i++) {
    if (exceptions[i] == dateStr) {
      s_lastTriggeredMinute = currentTotalMinutes;
      return;
    }
  }

  DayConfig today = weeklySchedules[ptm->tm_wday];
  bool weeklyActive = today.isActive;

  int dawnStart = (today.wakeUpHour * 60 + today.wakeUpMinute) - today.fadeWakeUp;
  if (dawnStart < 0) dawnStart += 1440;
  int sleepStart = (today.sleepHour * 60 + today.sleepMinute) - today.fadeSleep;
  if (sleepStart < 0) sleepStart += 1440;

  // Un réveil ou un coucher programmé passe avant une alerte en cours
  auto startOf = [](int hour, int minute, int fade) {
    return (hour * 60 + minute - fade + 1440) % 1440;
  };
  if ((weeklyActive && (currentTotalMinutes == dawnStart || currentTotalMinutes == sleepStart)) ||
      (oneTime.activeWake &&
       currentTotalMinutes == startOf(oneTime.wakeHour, oneTime.wakeMinute, oneTime.fadeWake)) ||
      (oneTime.activeSleep &&
       currentTotalMinutes == startOf(oneTime.sleepHour, oneTime.sleepMinute, oneTime.fadeSleep))) {
    AlertManager::end(state);
  }

  // Alarmes one-shot : se déclenchent même sans routine hebdomadaire active
  bool oneTimeWakeTriggered = false;
  if (oneTime.activeWake) {
    int otDawnStart = (oneTime.wakeHour * 60 + oneTime.wakeMinute) - oneTime.fadeWake;
    if (otDawnStart < 0) otDawnStart += 1440;
    if (currentTotalMinutes == otDawnStart) {
      oneTime.activeWake = false;  // Toujours consommer — évite le re-déclenchement le lendemain
      if (!state.userHasManualControl) {
        state.currentEffect = "sunrise";
        state.sunriseDurationMillis = (unsigned long)oneTime.fadeWake * MS_PER_MINUTE;
        state.sunriseStartMs = millis();
        state.isLiveMode = true;
        state.isLampOn = true;
        oneTimeWakeTriggered = true;
        onStateChange();
      }
    }
  }

  bool oneTimeSleepTriggered = false;
  if (oneTime.activeSleep) {
    int otSleepStart = (oneTime.sleepHour * 60 + oneTime.sleepMinute) - oneTime.fadeSleep;
    if (otSleepStart < 0) otSleepStart += 1440;
    if (currentTotalMinutes == otSleepStart) {
      oneTime.activeSleep = false;  // Toujours consommer
      if (!state.userHasManualControl) {
        state.currentEffect = "sunset";
        state.sunsetDurationMillis = (unsigned long)oneTime.fadeSleep * MS_PER_MINUTE;
        state.sunsetStartMs = millis();
        state.isLiveMode = true;
        state.isLampOn = true;
        oneTimeSleepTriggered = true;
        onStateChange();
      }
    }
  }

  // Routines hebdomadaires : ignorées si le jour n'est pas actif
  if (!weeklyActive) {
    s_lastTriggeredMinute = currentTotalMinutes;
    return;
  }

  if (!oneTimeWakeTriggered && currentTotalMinutes == dawnStart &&
      !state.isLampOn && !state.userHasManualControl) {
    state.currentEffect = "sunrise";
    state.sunriseDurationMillis = (unsigned long)today.fadeWakeUp * MS_PER_MINUTE;
    state.sunriseStartMs = millis();
    state.isLiveMode = true;
    state.isLampOn = true;
    onStateChange();
  } else if (!oneTimeSleepTriggered && currentTotalMinutes == sleepStart &&
             state.isLampOn && !state.userHasManualControl) {
    state.currentEffect = "sunset";
    state.sunsetDurationMillis = (unsigned long)today.fadeSleep * MS_PER_MINUTE;
    state.sunsetStartMs = millis();
    state.isLiveMode = true;
    state.isLampOn = true;
    onStateChange();
  }

  s_lastTriggeredMinute = currentTotalMinutes;
}

} // namespace Scheduler
