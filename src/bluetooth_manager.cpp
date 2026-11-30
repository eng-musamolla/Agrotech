#include "bluetooth_manager.h"

#include <Arduino.h>
#include <esp_bt.h>
#include <esp_err.h>
#include <esp_system.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <string>

namespace agrotech
{
namespace
{

const char *ServiceUuid = "89e4a001-6f7a-4b2f-9f31-8a4c320a1000";
const char *CommandUuid = "89e4a002-6f7a-4b2f-9f31-8a4c320a1000";
const char *RelayStateUuid = "89e4a003-6f7a-4b2f-9f31-8a4c320a1000";
const char *DhtUuid = "89e4a004-6f7a-4b2f-9f31-8a4c320a1000";
const char *Ds1Uuid = "89e4a005-6f7a-4b2f-9f31-8a4c320a1000";
const char *Ds2Uuid = "89e4a006-6f7a-4b2f-9f31-8a4c320a1000";
const char *ConnectionUuid = "89e4a007-6f7a-4b2f-9f31-8a4c320a1000";

struct QueuedRelayCommand
{
  uint8_t channel;
  bool isOn;
};

class ServerCallbacks final : public NimBLEServerCallbacks
{
public:
  ServerCallbacks(volatile bool &connected, volatile bool &authenticated)
      : connected_(connected), authenticated_(authenticated)
  {
  }

  void onConnect(NimBLEServer *, NimBLEConnInfo &connInfo) override
  {
    connected_ = true;
    authenticated_ = connInfo.isEncrypted() && connInfo.isAuthenticated();
  }

  void onDisconnect(NimBLEServer *, NimBLEConnInfo &, int) override
  {
    connected_ = false;
    authenticated_ = false;
    NimBLEDevice::startAdvertising();
  }

  void onAuthenticationComplete(NimBLEConnInfo &connInfo) override
  {
    authenticated_ = connInfo.isEncrypted() && connInfo.isAuthenticated();
  }

private:
  volatile bool &connected_;
  volatile bool &authenticated_;
};

class CommandCallbacks final : public NimBLECharacteristicCallbacks
{
public:
  explicit CommandCallbacks(QueueHandle_t queue) : queue_(queue) {}

  void onWrite(NimBLECharacteristic *characteristic,
               NimBLEConnInfo &connInfo) override
  {
    if (!connInfo.isEncrypted() || !connInfo.isAuthenticated())
    {
      Serial.println("Rejected BLE command; authenticated pairing is required.");
      return;
    }

    const std::string payload = characteristic->getValue();
    if ((payload.length() != 4 && payload.length() != 5) ||
        payload[0] < '1' || payload[0] > '4' || payload[1] != ':')
    {
      Serial.println("Rejected BLE command; use 1:ON, 1:OFF, ... 4:OFF.");
      return;
    }

    const std::string requestedState = payload.substr(2);
    if (requestedState != "ON" && requestedState != "OFF")
    {
      Serial.println("Rejected BLE command; state must be ON or OFF.");
      return;
    }

    QueuedRelayCommand command = {
        static_cast<uint8_t>(payload[0] - '1'),
        requestedState == "ON"};
    if (queue_ == nullptr || xQueueSend(queue_, &command, 0) != pdTRUE)
      Serial.println("BLE command queue full; command was not applied.");
  }

private:
  QueueHandle_t queue_;
};

NimBLECharacteristic *createSecureNotifyCharacteristic(NimBLEService *service,
                                                       const char *uuid)
{
  return service->createCharacteristic(
      uuid, NIMBLE_PROPERTY::READ | NIMBLE_PROPERTY::READ_ENC |
                NIMBLE_PROPERTY::READ_AUTHEN | NIMBLE_PROPERTY::NOTIFY);
}

} // namespace

void BluetoothManager::begin()
{
  const esp_err_t classicBtRelease = esp_bt_mem_release(ESP_BT_MODE_CLASSIC_BT);
  if (classicBtRelease != ESP_OK)
  {
    Serial.printf("Classic Bluetooth memory release failed: %s.\n",
                  esp_err_to_name(classicBtRelease));
  }

  commandQueue_ = xQueueCreate(4, sizeof(QueuedRelayCommand));
  if (commandQueue_ == nullptr)
  {
    Serial.println("BLE command queue creation failed; Bluetooth disabled.");
    return;
  }

  NimBLEDevice::init("Agrotech-ESP32");
  passkey_ = esp_random() % 1000000UL;
  NimBLEDevice::setSecurityAuth(true, true, true);
  NimBLEDevice::setSecurityPasskey(passkey_);
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_DISPLAY_ONLY);

  server_ = NimBLEDevice::createServer();
  server_->setCallbacks(
      new ServerCallbacks(clientConnected_, clientAuthenticated_));
  NimBLEService *service = server_->createService(ServiceUuid);

  NimBLECharacteristic *commandCharacteristic = service->createCharacteristic(
      CommandUuid, NIMBLE_PROPERTY::WRITE | NIMBLE_PROPERTY::WRITE_ENC |
                       NIMBLE_PROPERTY::WRITE_AUTHEN);
  commandCharacteristic->setCallbacks(new CommandCallbacks(commandQueue_));

  relayStateCharacteristic_ =
      createSecureNotifyCharacteristic(service, RelayStateUuid);
  dhtCharacteristic_ = createSecureNotifyCharacteristic(service, DhtUuid);
  ds1Characteristic_ = createSecureNotifyCharacteristic(service, Ds1Uuid);
  ds2Characteristic_ = createSecureNotifyCharacteristic(service, Ds2Uuid);
  connectionCharacteristic_ =
      createSecureNotifyCharacteristic(service, ConnectionUuid);

  NimBLEAdvertising *advertising = NimBLEDevice::getAdvertising();
  advertising->enableScanResponse(true);
  if (!advertising->addServiceUUID(ServiceUuid) ||
      !advertising->setName("Agrotech-ESP32") ||
      !advertising->start())
  {
    Serial.println("NimBLE advertising failed to start.");
    return;
  }

  Serial.println("BLE advertising as Agrotech-ESP32 (NimBLE).");
  Serial.printf("BLE pairing passkey: %06lu\n",
                static_cast<unsigned long>(passkey_));
}

void BluetoothManager::loop(const SensorReadings &readings,
                            RelayController &relays,
                            bool wifiConnected, bool mqttConnected)
{
  if (commandQueue_ != nullptr)
  {
    QueuedRelayCommand command;
    while (xQueueReceive(commandQueue_, &command, 0) == pdTRUE)
      relays.applyManualCommand(command.channel, command.isOn, "BLE");
  }

  if (clientConnected_ != wasConnected_)
  {
    wasConnected_ = clientConnected_;
    updateRelayStates(relays, false);
    updateTelemetry(readings);
    updateConnectionState(wifiConnected, mqttConnected, false);
  }

  if (clientAuthenticated_ != wasAuthenticated_)
  {
    wasAuthenticated_ = clientAuthenticated_;
    if (wasAuthenticated_)
    {
      updateRelayStates(relays, true);
      updateTelemetry(readings);
      updateConnectionState(wifiConnected, mqttConnected, true);
    }
  }

  updateConnectionState(wifiConnected, mqttConnected, true);
}

void BluetoothManager::updateRelayStates(const RelayController &relays, bool notify)
{
  if (relayStateCharacteristic_ == nullptr)
    return;

  char value[24];
  snprintf(value, sizeof(value), "%s,%s,%s,%s",
           relays.state(0) ? "ON" : "OFF",
           relays.state(1) ? "ON" : "OFF",
           relays.state(2) ? "ON" : "OFF",
           relays.state(3) ? "ON" : "OFF");
  relayStateCharacteristic_->setValue(value);
  if (notify && clientAuthenticated_)
    relayStateCharacteristic_->notify();
}

void BluetoothManager::updateTelemetry(const SensorReadings &readings)
{
  if (dhtCharacteristic_ == nullptr)
    return;

  char dhtValue[24];
  char ds1Value[12];
  char ds2Value[12];
  if (isnan(readings.dhtTemperature) || isnan(readings.humidity))
    snprintf(dhtValue, sizeof(dhtValue), "null,null");
  else
    snprintf(dhtValue, sizeof(dhtValue), "%.1f,%.1f",
             readings.dhtTemperature, readings.humidity);

  if (isnan(readings.ds18b20_1))
    snprintf(ds1Value, sizeof(ds1Value), "null");
  else
    snprintf(ds1Value, sizeof(ds1Value), "%.1f", readings.ds18b20_1);

  if (isnan(readings.ds18b20_2))
    snprintf(ds2Value, sizeof(ds2Value), "null");
  else
    snprintf(ds2Value, sizeof(ds2Value), "%.1f", readings.ds18b20_2);

  dhtCharacteristic_->setValue(dhtValue);
  ds1Characteristic_->setValue(ds1Value);
  ds2Characteristic_->setValue(ds2Value);
  if (clientAuthenticated_)
  {
    dhtCharacteristic_->notify();
    ds1Characteristic_->notify();
    ds2Characteristic_->notify();
  }
}

void BluetoothManager::updateConnectionState(bool wifiConnected,
                                             bool mqttConnected, bool notify)
{
  if (connectionCharacteristic_ == nullptr)
    return;

  char value[24];
  snprintf(value, sizeof(value), "WIFI=%u,MQTT=%u",
           wifiConnected ? 1 : 0, mqttConnected ? 1 : 0);
  if (strcmp(previousConnectionValue_, value) == 0)
    return;

  connectionCharacteristic_->setValue(value);
  if (notify && clientAuthenticated_)
    connectionCharacteristic_->notify();
  snprintf(previousConnectionValue_, sizeof(previousConnectionValue_), "%s", value);
}

bool BluetoothManager::connected() const
{
  return clientConnected_;
}

uint32_t BluetoothManager::passkey() const
{
  return passkey_;
}

} // namespace agrotech
