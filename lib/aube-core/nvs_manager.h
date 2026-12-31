#pragma once
#include <Arduino.h>
#include "aube_types.h"

namespace NvsManager {
  void loadWifi(String& ssid, String& pass, String& claimToken);
  void saveWifi(const String& ssid, const String& pass, const String& claimToken);
  void clearWifi();

  uint16_t loadNumLeds(uint16_t defaultVal = 30);
  void saveNumLeds(uint16_t numLeds);

  void loadSchedules(DayConfig* schedules, int count);
  void saveSchedules(const DayConfig* schedules, int count);

  void loadExceptions(String* exceptions, int& count, int maxCount);
  void saveExceptions(const String* exceptions, int count);

  void loadGroups(String* groups, int& count, int maxCount);
  void saveGroups(const String* groups, int count);

  bool loadJustUpdated();
  void saveJustUpdated(bool value);
}
