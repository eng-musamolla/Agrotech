#include "sensor_manager.h"

#include <Arduino.h>
#include <DHT.h>
#include <DallasTemperature.h>
#include <OneWire.h>

namespace agrotech
{
namespace
{

const uint8_t OneWirePin = 4;
const uint8_t DhtPin = 32;
const uint8_t DhtType = DHT22;
const uint8_t Mq137Pin = 34;
const uint32_t Mq137WarmupMs = 30000;
const uint8_t Sensor1Address[8] = {0x28, 0x40, 0x1E, 0x75, 0xD0, 0x01, 0x3C, 0x5C};
const uint8_t Sensor2Address[8] = {0x28, 0xA1, 0x33, 0x78, 0x00, 0x00, 0x00, 0x0B};

// const uint8_t Sensor2Address[8] = {0x28, 0xA1, 0x33, 0x78, 0x00, 0x00, 0x00, 0x5C};

OneWire oneWire(OneWirePin);
DallasTemperature ds18b20(&oneWire);
DHT dht(DhtPin, DhtType);

} // namespace

void SensorManager::begin()
{
  ds18b20.begin();
  ds18b20.setResolution(12);
  ds18b20.setWaitForConversion(true);
  dht.begin();
  analogReadResolution(12);
  analogSetPinAttenuation(Mq137Pin, ADC_11db);
}

float SensorManager::readDs18b20(const uint8_t address[8])
{
  return ds18b20.getTempC(address);
}

SensorReadings SensorManager::read()
{
  ds18b20.requestTemperatures();

  SensorReadings readings;
  readings.dhtTemperature = dht.readTemperature();
  readings.humidity = dht.readHumidity();
  const float temperature1 = readDs18b20(Sensor1Address);
  const float temperature2 = readDs18b20(Sensor2Address);
  readings.ds18b20_1 = temperature1 == DEVICE_DISCONNECTED_C ? NAN : temperature1;
  readings.ds18b20_2 = temperature2 == DEVICE_DISCONNECTED_C ? NAN : temperature2;

  static uint32_t mq137StartedAt = millis();
  if (millis() - mq137StartedAt >= Mq137WarmupMs)
  {
    uint32_t accumulatedMillivolts = 0;
    for (uint8_t sample = 0; sample < 10; ++sample)
      accumulatedMillivolts += analogReadMilliVolts(Mq137Pin);
    readings.mq137Voltage =
        static_cast<float>(accumulatedMillivolts) / 10000.0f;
  }

  return readings;
}

} // namespace agrotech
