#pragma once
#include <Arduino.h>
#include <functional>
#include "aube_types.h"

namespace MqttManager {
  struct Config {
    const char* server;
    int port;
    const char* user;
    const char* password;
    int bufferSize;
  };

  void setup(const Config& cfg,
             const String& chipId,
             const String& version,
             const String& model,
             const String& claimToken,
             LampState& state,
             DayConfig* weeklySchedules,
             OneTimeSchedule& oneTime,
             String* exceptions, int& numExceptions,
             uint16_t& numLeds,
             GroupConfig& groupConfig,
             const char** supportedEffects, int numSupportedEffects,
             std::function<void()> onCheckForUpdates,
             std::function<void()> onRestart,
             std::function<void()> onForgetWifi);

  void maintain();
  void processLoop();
  void publishState();
  void publishStatus(const String& version, const String& model,
                     int rssi, const String& claimToken,
                     const char** effects, int numEffects);
  void publishOtaProgress(int percent);
  void log(const String& msg);
  bool isConnected();
  void applyPendingCommand();
  void updateGroupSubscriptions(const GroupConfig& newConfig);
  // Sets the callback for extra topics (subscribeExtra). Overwrites any previous callback.
  void setCustomTopicCallback(std::function<void(const char*, byte*, unsigned int)> cb);
  void subscribeExtra(const String& topic);
  void unsubscribeExtra(const String& topic);
  void publishExtra(const String& topic, const String& payload);
}
