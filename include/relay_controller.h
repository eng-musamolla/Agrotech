#pragma once

#include "app_types.h"

#include <ArduinoJson.h>
#include <stddef.h>
#include <stdint.h>

namespace agrotech
{

class RelayController
{
public:
  static const size_t Count = 4;
  typedef void (*StateCallback)(size_t channel, bool isOn);

  void begin();
  void setStateCallback(StateCallback callback);
  void evaluateAutomation(const SensorReadings &readings);
  bool applyConfigJson(const uint8_t *payload, size_t length);
  void applyManualCommand(size_t channel, bool isOn, const char *source);
  bool state(size_t channel) const;

private:
  struct Config
  {
    bool configured;
    bool enabled;
    bool automatic;
    bool manualState;
    uint8_t sensorIndex;
    float onAbove;
    float offBelow;
  };

  bool parseConfig(JsonObjectConst object, Config &config);
  void setState(size_t channel, bool isOn, bool forceReport = false);

  bool states_[Count] = {};
  bool manualOverrides_[Count] = {};
  Config configs_[Count] = {};
  StateCallback stateCallback_ = nullptr;
};

} // namespace agrotech
