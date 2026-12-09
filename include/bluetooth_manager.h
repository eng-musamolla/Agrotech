#pragma once

#include "app_types.h"
#include "mqtt_manager.h"
#include "relay_controller.h"
#include "wifi_provisioning.h"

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
            MqttManager &mqtt);
  void updateRelayStates(const RelayController &relays, bool notify);
  void updateTelemetry(const SensorReadings &readings);
  bool connected() const;
  uint32_t passkey() const;

private:
  void updateConnectionState(bool wifiConnected, bool cellularConnected,
                             bool mqttConnected, bool notify);
  void updateLocalTelemetry(const SensorReadings &readings, bool forceNotify);
  void updateLocalState(const RelayController &relays, bool forceNotify);
  void processProvisioningEvent(const WifiProvisioningEvent &event,
                                uint16_t connectionHandle, bool notify,
                                MqttManager &mqtt);
  void sendProvisioningStatus(uint16_t transferId,
                              WifiProvisioningStatus status,
                              WifiProvisioningError error,
                              uint16_t connectionHandle, bool notify);
  void processBleEvents(MqttManager &mqtt);
  void processWifiStatusEvents(MqttManager &mqtt);

  NimBLEServer *server_ = nullptr;
  NimBLECharacteristic *relayStateCharacteristic_ = nullptr;
  NimBLECharacteristic *dhtCharacteristic_ = nullptr;
  NimBLECharacteristic *ds1Characteristic_ = nullptr;
  NimBLECharacteristic *ds2Characteristic_ = nullptr;
  NimBLECharacteristic *connectionCharacteristic_ = nullptr;
  NimBLECharacteristic *wifiProvisioningCharacteristic_ = nullptr;
  NimBLECharacteristic *wifiProvisioningStatusCharacteristic_ = nullptr;
  NimBLECharacteristic *localTelemetryCharacteristic_ = nullptr;
  NimBLECharacteristic *localStateCharacteristic_ = nullptr;
  QueueHandle_t commandQueue_ = nullptr;
  QueueHandle_t bleEventQueue_ = nullptr;
  volatile bool clientConnected_ = false;
  volatile bool clientAuthenticated_ = false;
  volatile uint16_t activeConnectionHandle_ = 0xffff;
  volatile bool bleQueueOverflowed_ = false;
  volatile uint16_t bleQueueOverflowHandle_ = 0xffff;
  bool wasConnected_ = false;
  bool wasAuthenticated_ = false;
  uint32_t passkey_ = 0;
  WifiProvisioningTransfer wifiTransfer_;
  uint16_t provisioningClientTransferId_ = 0;
  uint16_t provisioningConnectionHandle_ = 0xffff;
  bool hasProvisioningClientTransfer_ = false;
  char previousConnectionValue_[40] = "";
  char previousLocalTelemetry_[128] = "";
  char previousLocalState_[192] = "";
  unsigned long lastLocalTelemetryNotify_ = 0;
  unsigned long lastLocalStateNotify_ = 0;
};

} // namespace agrotech
