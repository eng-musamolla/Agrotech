#pragma once

#include "app_types.h"

#include <ArduinoJson.h>
#include <Preferences.h>
#include <stddef.h>
#include <stdint.h>

namespace agrotech
{

class RelayController
{
public:
  static const size_t Count = 4;
  static const size_t ConfigPayloadCapacity = 512;
  typedef void (*StateCallback)(size_t channel, bool isOn);

  void begin();
  void setStateCallback(StateCallback callback);
  void evaluateAutomation(const SensorReadings &readings);
  bool applyConfigJson(const uint8_t *payload, size_t length);
  void applyManualCommand(size_t channel, bool isOn, const char *source);
  bool state(size_t channel) const;
  const char *operatingMode() const;
  void reportAllStates(bool forceReport = true);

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
  bool parseConfigJson(const uint8_t *payload, size_t length,
                       Config (&configs)[Count], bool logErrors);
  bool persistConfig(const uint8_t *payload, size_t length);
  bool readConfigRecord(const char *key, uint32_t &sequence,
                        Config (&configs)[Count]);
  void loadConfig();
  void setState(size_t channel, bool isOn, bool forceReport = false);

  bool states_[Count] = {};
  bool manualOverrides_[Count] = {};
  Config configs_[Count] = {};
  StateCallback stateCallback_ = nullptr;
  Preferences preferences_;
  bool storageReady_ = false;
  int8_t activeStorageSlot_ = -1;
  uint32_t storageSequence_ = 0;
};

} // namespace agrotech
