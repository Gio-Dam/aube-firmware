#pragma once
#include <Arduino.h>
#include <functional>

namespace WifiManager {
  struct APConfig {
    String chipId;
    String apiBaseUrl;
    String claimToken;
  };

  // Attempts WiFi connection. onTick() called every 20ms while waiting (for LED animations).
  // Returns true if connected within 30s.
  bool connect(const String& ssid, const String& pass,
               std::function<void()> onTick);

  // Starts AP mode with setup web page.
  // onSaved(ssid, pass, claimToken) called when user submits form, before ESP.restart().
  void startAP(const APConfig& cfg,
               std::function<void(const String&, const String&, const String&)> onSaved);

  void handleClient();
  bool isInAPMode();

  // Call in loop() when WiFi is disconnected. Handles reconnection timing and fallback to AP.
  // Returns true if WiFi just reconnected (use to trigger checkForUpdates).
  // onTick: called each loop iteration for LED animation
  // onMaxFailures: called when failedAttempts >= maxFailures (should start AP)
  bool handleDisconnection(bool& provisioned, int& failedAttempts, int maxFailures,
                            unsigned long& lastAttemptMs,
                            std::function<void()> onTick,
                            std::function<void()> onMaxFailures);
}
