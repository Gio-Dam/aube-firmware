#pragma once
#include <Arduino.h>
#include <functional>
#include "aube_types.h"

namespace Scheduler {
  void setup();
  void update();
  void check(LampState& state,
             DayConfig* weeklySchedules,
             OneTimeSchedule& oneTime,
             const String* exceptions, int numExceptions,
             std::function<void()> onStateChange);
}
