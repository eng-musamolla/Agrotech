#pragma once

#include "app_types.h"
#include "relay_controller.h"

#include <NimBLEDevice.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <stdint.h>

namespace agrotech
{

class BluetoothManager
{
public:
  void begin();
  void loop(const SensorReadings &readings, RelayController &relays,
            bool wifiConnected, bool mqttConnected);
  void updateRelayStates(const RelayController &relays, bool notify);
  void updateTelemetry(const SensorReadings &readings);
  bool connected() const;
  uint32_t passkey() const;

private:
  void updateConnectionState(bool wifiConnected, bool mqttConnected, bool notify);

  NimBLEServer *server_ = nullptr;
  NimBLECharacteristic *relayStateCharacteristic_ = nullptr;
  NimBLECharacteristic *dhtCharacteristic_ = nullptr;
  NimBLECharacteristic *ds1Characteristic_ = nullptr;
  NimBLECharacteristic *ds2Characteristic_ = nullptr;
  NimBLECharacteristic *connectionCharacteristic_ = nullptr;
  QueueHandle_t commandQueue_ = nullptr;
  volatile bool clientConnected_ = false;
  volatile bool clientAuthenticated_ = false;
  bool wasConnected_ = false;
  bool wasAuthenticated_ = false;
  uint32_t passkey_ = 0;
  char previousConnectionValue_[24] = "";
};

} // namespace agrotech
