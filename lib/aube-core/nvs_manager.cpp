#include "nvs_manager.h"
#include <Preferences.h>

namespace NvsManager {

void loadWifi(String& ssid, String& pass, String& claimToken) {
  Preferences prefs;
  prefs.begin("wifi", true);
  ssid = prefs.getString("ssid", "");
  pass = prefs.getString("pass", "");
  claimToken = prefs.getString("claimToken", "");
  prefs.end();
}

void saveWifi(const String& ssid, const String& pass, const String& claimToken) {
  Preferences prefs;
  prefs.begin("wifi", false);
  prefs.putString("ssid", ssid);
  prefs.putString("pass", pass);
  prefs.putString("claimToken", claimToken);
  prefs.end();
}

void clearWifi() {
  Preferences prefs;
  prefs.begin("wifi", false);
  prefs.clear();
  prefs.end();
}

uint16_t loadNumLeds(uint16_t defaultVal) {
  Preferences prefs;
  prefs.begin("config", true);
  uint16_t v = prefs.getUShort("numLeds", defaultVal);
  prefs.end();
  return v;
}

void saveNumLeds(uint16_t numLeds) {
  Preferences prefs;
  prefs.begin("config", false);
  prefs.putUShort("numLeds", numLeds);
  prefs.end();
}

void loadSchedules(DayConfig* schedules, int count) {
  Preferences prefs;
  prefs.begin("config", true);
  size_t len = prefs.getBytes("schedules", schedules, sizeof(DayConfig) * count);
  prefs.end();
  if (len != sizeof(DayConfig) * count) {
    for (int i = 0; i < count; i++) {
      schedules[i] = { false, 7, 0, 22, 0, 30, 30 };
    }
  }
}

void saveSchedules(const DayConfig* schedules, int count) {
  Preferences prefs;
  prefs.begin("config", false);
  prefs.putBytes("schedules", schedules, sizeof(DayConfig) * count);
  prefs.end();
}

static void parseCSV(const String& csv, String* out, int& count, int maxCount) {
  count = 0;
  if (csv.length() == 0) return;
  int start = 0;
  while (start < (int)csv.length() && count < maxCount) {
    int comma = csv.indexOf(',', start);
    if (comma == -1) { out[count++] = csv.substring(start); break; }
    out[count++] = csv.substring(start, comma);
    start = comma + 1;
  }
}

static String toCSV(const String* arr, int count) {
  String s;
  for (int i = 0; i < count; i++) {
    if (i > 0) s += ",";
    s += arr[i];
  }
  return s;
}

void loadExceptions(String* exceptions, int& count, int maxCount) {
  Preferences prefs;
  prefs.begin("config", true);
  String s = prefs.getString("exceptions", "");
  prefs.end();
  parseCSV(s, exceptions, count, maxCount);
}

void saveExceptions(const String* exceptions, int count) {
  Preferences prefs;
  prefs.begin("config", false);
  prefs.putString("exceptions", toCSV(exceptions, count));
  prefs.end();
}

void loadGroups(String* groups, int& count, int maxCount) {
  Preferences prefs;
  prefs.begin("config", true);
  String s = prefs.getString("groups", "");
  prefs.end();
  parseCSV(s, groups, count, maxCount);
}

void saveGroups(const String* groups, int count) {
  Preferences prefs;
  prefs.begin("config", false);
  prefs.putString("groups", toCSV(groups, count));
  prefs.end();
}

bool loadJustUpdated() {
  Preferences prefs;
  prefs.begin("ota", true);
  bool v = prefs.getBool("justUpdated", false);
  prefs.end();
  return v;
}

void saveJustUpdated(bool value) {
  Preferences prefs;
  prefs.begin("ota", false);
  prefs.putBool("justUpdated", value);
  prefs.end();
}

} // namespace NvsManager
