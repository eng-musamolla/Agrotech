#include "bluetooth_manager.h"
#include "display_manager.h"
#include "mqtt_manager.h"
#include "relay_controller.h"
#include "sensor_manager.h"

#include <Arduino.h>

#ifndef LED_BUILTIN
#define LED_BUILTIN 2
#endif

namespace
{

const unsigned long SensorIntervalMs = 2000;
const bool BluetoothEnabled = true;

agrotech::BluetoothManager bluetooth;
agrotech::DisplayManager display;
agrotech::MqttManager mqtt;
agrotech::RelayController relays;
agrotech::SensorManager sensors;
agrotech::SensorReadings latestReadings;
unsigned long lastSensorRead = 0;

void onRelayStateChanged(size_t channel, bool isOn)
{
  mqtt.publishRelayState(channel, isOn);
  if (BluetoothEnabled)
    bluetooth.updateRelayStates(relays, true);
}

void updateStatusLed()
{
  bool ledOn;
  if (mqtt.connected())
  {
    ledOn = true;
  }
  else
  {
    const unsigned long phase = millis() % 1200;
    if (mqtt.wifiConnected())
      ledOn = phase < 120 || (phase >= 240 && phase < 360);
    else
      ledOn = phase < 120;
  }

  digitalWrite(LED_BUILTIN, ledOn ? HIGH : LOW);
}

} // namespace

void setup()
{
  Serial.begin(9600);
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, LOW);

  display.begin();
  if (BluetoothEnabled)
    bluetooth.begin();
  else
    Serial.println("Bluetooth disabled for MQTT TLS memory diagnostic.");
  relays.begin();
  sensors.begin();
  relays.setStateCallback(onRelayStateChanged);
  if (BluetoothEnabled)
  {
    bluetooth.updateRelayStates(relays, false);
    bluetooth.updateTelemetry(latestReadings);
  }
  mqtt.begin(relays);

  Serial.println("Status LED: 1 flash=no Wi-Fi, 2 flashes=Wi-Fi/no MQTT, solid=MQTT connected.");
}

void loop()
{
  mqtt.loop();
  if (BluetoothEnabled)
    bluetooth.loop(latestReadings, relays,
                   mqtt.wifiConnected(), mqtt.connected());
  updateStatusLed();
  display.update(latestReadings, relays, mqtt.wifiConnected(),
                 mqtt.connected(), bluetooth.connected(), bluetooth.passkey(),
                 BluetoothEnabled);

  const unsigned long now = millis();
  if (now - lastSensorRead < SensorIntervalMs)
    return;
  lastSensorRead = now;

  latestReadings = sensors.read();
  mqtt.setLatestReadings(latestReadings);
  relays.evaluateAutomation(latestReadings);
  if (BluetoothEnabled)
    bluetooth.updateTelemetry(latestReadings);
  mqtt.publishTelemetry(latestReadings);
}
