#pragma once

#include "app_types.h"
#include "relay_controller.h"

#include <stdint.h>

namespace agrotech
{

class DisplayManager
{
public:
  void begin();
  void update(const SensorReadings &readings, const RelayController &relays,
              const char *networkPath, bool mqttConnected,
              bool bluetoothConnected, uint32_t pairingPasskey,
              bool bluetoothEnabled, const char *gprsStatus);

private:
  void printTemperature(const char *label, float temperature);
  bool ready_ = false;
  unsigned long lastUpdate_ = 0;
};

} // namespace agrotech
