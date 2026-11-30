#pragma once

#include "app_types.h"

namespace agrotech
{

class SensorManager
{
public:
  void begin();
  SensorReadings read();

private:
  float readDs18b20(const uint8_t address[8]);
};

} // namespace agrotech
