#pragma once

#include <math.h>
#include <stddef.h>

namespace agrotech
{

struct SensorReadings
{
  float dhtTemperature;
  float humidity;
  float ds18b20_1;
  float ds18b20_2;

  SensorReadings()
      : dhtTemperature(NAN), humidity(NAN),
        ds18b20_1(NAN), ds18b20_2(NAN)
  {
  }

  float value(size_t index) const
  {
    switch (index)
    {
    case 0:
      return dhtTemperature;
    case 1:
      return humidity;
    case 2:
      return ds18b20_1;
    case 3:
      return ds18b20_2;
    default:
      return NAN;
    }
  }
};

} // namespace agrotech
