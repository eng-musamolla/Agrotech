#include "bluetooth_manager.h"
#include "display_manager.h"
#include "firmware_update.h"
#include "mqtt_manager.h"
#include "relay_controller.h"
#include "sensor_manager.h"

#include <Arduino.h>
#include <esp_system.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <math.h>
#include <string.h>

#ifndef LED_BUILTIN
#define LED_BUILTIN 2
#endif

namespace
{

const unsigned long SensorIntervalMs = 2500;
const bool BluetoothEnabled = true;

QueueHandle_t sensorReadingsQueue = nullptr;
bool sensorTaskEnabled = false;
agrotech::BluetoothManager bluetooth;
agrotech::DisplayManager display;
agrotech::FirmwareUpdate firmwareUpdate;
agrotech::MqttManager mqtt;
agrotech::RelayController relays;
agrotech::SensorManager sensors;
agrotech::SensorReadings latestReadings;
unsigned long lastSensorRead = 0;

void printTemperature(const char *label, float temperature)
{
  Serial.print(label);
  if (isnan(temperature))
  {
    Serial.println("not detected");
    return;
  }

  Serial.print(temperature, 1);
  Serial.println(" C");
}

void printSensorReadings(const agrotech::SensorReadings &readings)
{
  Serial.print("DHT22    : ");
  if (isnan(readings.dhtTemperature) || isnan(readings.humidity))
  {
    Serial.println("read failed");
  }
  else
  {
    Serial.print(readings.dhtTemperature, 1);
    Serial.print(" C, ");
    Serial.print(readings.humidity, 1);
    Serial.println(" %");
  }

  printTemperature("Sensor 01: ", readings.ds18b20_1);
  printTemperature("Sensor 02: ", readings.ds18b20_2);
  Serial.print("MQ137    : ");
  if (isnan(readings.mq137Voltage))
    Serial.println("warming up");
  else
  {
    Serial.print(readings.mq137Voltage, 3);
    Serial.println(" V");
  }
  Serial.print("NH3 ppm  : ");
  if (isnan(readings.nh3Ppm))
    Serial.println("uncalibrated");
  else
  {
    Serial.print(readings.nh3Ppm, 1);
    Serial.println(" ppm");
  }
  Serial.println();
}

void sensorReadTask(void *parameter)
{
  agrotech::SensorManager *sensorManager =
      static_cast<agrotech::SensorManager *>(parameter);
  TickType_t lastWakeTime = xTaskGetTickCount();
  const TickType_t interval = pdMS_TO_TICKS(SensorIntervalMs);

  while (true)
  {
    vTaskDelayUntil(&lastWakeTime, interval);
    const agrotech::SensorReadings readings = sensorManager->read();
    if (xQueueOverwrite(sensorReadingsQueue, &readings) != pdPASS)
      Serial.println("Failed to queue sensor readings.");
  }
}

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
    if (mqtt.internetConnected())
      ledOn = phase < 120 || (phase >= 240 && phase < 360);
    else
      ledOn = phase < 120;
  }

  digitalWrite(LED_BUILTIN, ledOn ? HIGH : LOW);
}

void processSerialCommands()
{
  static char command[16] = {};
  static size_t length = 0;
  static bool overflow = false;

  while (Serial.available() > 0)
  {
    const char character = static_cast<char>(Serial.read());
    if (character == '\r' || character == '\n')
    {
      if (!overflow && strcmp(command, "SMS_TEST") == 0)
      {
        if (!mqtt.requestSmsTest())
          Serial.println("SMS_TEST could not be started.");
      }
      else if (length > 0 || overflow)
      {
        Serial.println("Unknown serial command.");
      }

      memset(command, 0, sizeof(command));
      length = 0;
      overflow = false;
      continue;
    }

    if (length + 1 < sizeof(command))
      command[length++] = character;
    else
      overflow = true;
  }
}

} // namespace

void setup()
{
  Serial.begin(9600);
  Serial.printf("ESP32 reset reason: %d\n",
                static_cast<int>(esp_reset_reason()));
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, LOW);

  display.begin();
  if (BluetoothEnabled)
    bluetooth.begin();
  else
    Serial.println("Bluetooth disabled for MQTT TLS memory diagnostic.");
  relays.setStateCallback(onRelayStateChanged);
  relays.begin();
  sensors.begin();
  if (BluetoothEnabled)
  {
    bluetooth.updateRelayStates(relays, false);
    bluetooth.updateTelemetry(latestReadings);
  }
  mqtt.begin(relays);

  sensorReadingsQueue = xQueueCreate(1, sizeof(agrotech::SensorReadings));
  if (sensorReadingsQueue == nullptr)
  {
    Serial.println(
        "WARNING: Could not create sensor queue; using loop-based reads.");
  }
  else if (xTaskCreate(sensorReadTask, "sensor-read", 4096, &sensors, 1,
                       nullptr) == pdPASS)
  {
    sensorTaskEnabled = true;
  }
  else
  {
    vQueueDelete(sensorReadingsQueue);
    sensorReadingsQueue = nullptr;
    Serial.println(
        "WARNING: Could not create sensor task; using loop-based reads.");
  }

  Serial.println("Status LED: 1 flash=offline, 2 flashes=internet/no MQTT, solid=MQTT connected.");
}

void loop()
{
  processSerialCommands();
  mqtt.loop();
  if (BluetoothEnabled)
    bluetooth.loop(latestReadings, relays, mqtt);
  updateStatusLed();
  display.update(latestReadings, relays, mqtt.networkPathName(),
                 mqtt.connected(), bluetooth.connected(),
                 bluetooth.passkey(), BluetoothEnabled,
                 mqtt.cellularStatusName());

  char firmwareManifest[1024];
  const bool allRelaysOff = !relays.state(0) && !relays.state(1) &&
                            !relays.state(2) && !relays.state(3);
  if (mqtt.takeFirmwareManifest(firmwareManifest, sizeof(firmwareManifest)))
  {
    if (!allRelaysOff)
      mqtt.publishFirmwareUpdateStatus("deferred: relay active");
    else if (firmwareUpdate.install(
                 reinterpret_cast<const uint8_t *>(firmwareManifest),
                 strlen(firmwareManifest), mqtt))
    {
      delay(100);
      ESP.restart();
    }
  }

  agrotech::SensorReadings newReadings;
  if (sensorTaskEnabled)
  {
    if (xQueueReceive(sensorReadingsQueue, &newReadings, 0) != pdTRUE)
      return;
  }
  else
  {
    const unsigned long now = millis();
    if (now - lastSensorRead < SensorIntervalMs)
      return;
    lastSensorRead = now;
    newReadings = sensors.read();
  }

  latestReadings = newReadings;
  printSensorReadings(latestReadings);
  mqtt.setLatestReadings(latestReadings);
  relays.evaluateAutomation(latestReadings);
  if (BluetoothEnabled)
    bluetooth.updateTelemetry(latestReadings);
  mqtt.publishTelemetry(latestReadings);
}
