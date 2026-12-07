#pragma once
#include <Arduino.h>
#include <functional>

namespace OtaManager {
  // log       : called for each log message (can be forwarded to MQTT)
  // onProgress: (progress_bytes, total_bytes) called during download
  void checkForUpdates(const String& deviceId,
                       const String& version,
                       const String& apiBaseUrl,
                       std::function<void(const String&)> log,
                       std::function<void(int, int)> onProgress);
}
