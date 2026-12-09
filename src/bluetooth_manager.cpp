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
const char *WifiProvisioningUuid = "89e4a008-6f7a-4b2f-9f31-8a4c320a1000";
const char *WifiProvisioningStatusUuid = "89e4a009-6f7a-4b2f-9f31-8a4c320a1000";
const char *LocalTelemetryUuid = "89e4a00a-6f7a-4b2f-9f31-8a4c320a1000";
const char *LocalStateUuid = "89e4a00b-6f7a-4b2f-9f31-8a4c320a1000";
const uint16_t NoConnectionHandle = 0xffff;
const size_t MaxBleFrameBytes = 20;
const unsigned long LocalNotifyIntervalMs = 15000;

enum class BleEventType : uint8_t
{
  Write,
  OversizedWrite,
  Disconnected
};

struct QueuedRelayCommand
{
  uint8_t channel;
  bool isOn;
};

struct BleEvent
{
  BleEventType type;
  uint16_t connectionHandle;
  uint8_t length;
  uint8_t frame[MaxBleFrameBytes];
};

class ServerCallbacks final : public NimBLEServerCallbacks
{
public:
  ServerCallbacks(volatile bool &connected, volatile bool &authenticated,
                  volatile uint16_t &activeConnectionHandle,
                  QueueHandle_t eventQueue)
      : connected_(connected), authenticated_(authenticated),
        activeConnectionHandle_(activeConnectionHandle),
        eventQueue_(eventQueue)
  {
  }

  void onConnect(NimBLEServer *server, NimBLEConnInfo &connInfo) override
  {
    const uint16_t handle = connInfo.getConnHandle();
    if (activeConnectionHandle_ != NoConnectionHandle &&
        activeConnectionHandle_ != handle)
    {
      server->disconnect(connInfo);
      return;
    }

    activeConnectionHandle_ = handle;
    connected_ = true;
    authenticated_ = connInfo.isEncrypted() && connInfo.isAuthenticated();
  }

  void onDisconnect(NimBLEServer *, NimBLEConnInfo &connInfo, int) override
  {
    const uint16_t handle = connInfo.getConnHandle();
    if (activeConnectionHandle_ == handle)
    {
      activeConnectionHandle_ = NoConnectionHandle;
      connected_ = false;
      authenticated_ = false;
      BleEvent event = {};
      event.type = BleEventType::Disconnected;
      event.connectionHandle = handle;
      if (eventQueue_ != nullptr)
        xQueueSend(eventQueue_, &event, 0);
    }
    NimBLEDevice::startAdvertising();
  }

  void onAuthenticationComplete(NimBLEConnInfo &connInfo) override
  {
    if (activeConnectionHandle_ == connInfo.getConnHandle())
      authenticated_ = connInfo.isEncrypted() && connInfo.isAuthenticated();
  }

private:
  volatile bool &connected_;
  volatile bool &authenticated_;
  volatile uint16_t &activeConnectionHandle_;
  QueueHandle_t eventQueue_;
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

class WifiProvisioningCallbacks final : public NimBLECharacteristicCallbacks
{
public:
  WifiProvisioningCallbacks(QueueHandle_t eventQueue,
                            volatile bool &queueOverflowed,
                            volatile uint16_t &overflowHandle)
      : eventQueue_(eventQueue), queueOverflowed_(queueOverflowed),
        overflowHandle_(overflowHandle)
  {
  }

  void onWrite(NimBLECharacteristic *characteristic,
               NimBLEConnInfo &connInfo) override
  {
    if (!connInfo.isEncrypted() || !connInfo.isAuthenticated())
    {
      Serial.println("Rejected BLE Wi-Fi write; authenticated pairing is required.");
      return;
    }

    const std::string payload = characteristic->getValue();
    BleEvent event = {};
    event.connectionHandle = connInfo.getConnHandle();
    if (payload.length() > MaxBleFrameBytes)
    {
      event.type = BleEventType::OversizedWrite;
    }
    else
    {
      event.type = BleEventType::Write;
      event.length = static_cast<uint8_t>(payload.length());
      if (!payload.empty())
        memcpy(event.frame, payload.data(), payload.length());
    }

    if (eventQueue_ == nullptr || xQueueSend(eventQueue_, &event, 0) != pdTRUE)
    {
      queueOverflowed_ = true;
      overflowHandle_ = connInfo.getConnHandle();
      Serial.println("BLE provisioning event queue full; frame rejected.");
    }
  }

private:
  QueueHandle_t eventQueue_;
  volatile bool &queueOverflowed_;
  volatile uint16_t &overflowHandle_;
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
  bleEventQueue_ = xQueueCreate(16, sizeof(BleEvent));
  if (commandQueue_ == nullptr || bleEventQueue_ == nullptr)
  {
    Serial.println("BLE queue creation failed; Bluetooth disabled.");
    return;
  }

  NimBLEDevice::init("Agrotech-ESP32");
  passkey_ = esp_random() % 1000000UL;
  NimBLEDevice::setSecurityAuth(true, true, true);
  NimBLEDevice::setSecurityPasskey(passkey_);
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_DISPLAY_ONLY);
  if (!NimBLEDevice::setMTU(185))
    Serial.println("BLE preferred MTU setup failed; client may need a smaller JSON payload.");

  server_ = NimBLEDevice::createServer();
  server_->setCallbacks(new ServerCallbacks(
      clientConnected_, clientAuthenticated_, activeConnectionHandle_,
      bleEventQueue_));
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
  wifiProvisioningCharacteristic_ = service->createCharacteristic(
      WifiProvisioningUuid, NIMBLE_PROPERTY::WRITE |
                                NIMBLE_PROPERTY::WRITE_ENC |
                                NIMBLE_PROPERTY::WRITE_AUTHEN);
  wifiProvisioningCharacteristic_->setCallbacks(new WifiProvisioningCallbacks(
      bleEventQueue_, bleQueueOverflowed_, bleQueueOverflowHandle_));
  wifiProvisioningStatusCharacteristic_ =
      createSecureNotifyCharacteristic(service, WifiProvisioningStatusUuid);
  localTelemetryCharacteristic_ =
      createSecureNotifyCharacteristic(service, LocalTelemetryUuid);
  localStateCharacteristic_ =
      createSecureNotifyCharacteristic(service, LocalStateUuid);
  wifiProvisioningStatusCharacteristic_->setValue(
      "{\"transferId\":0,\"status\":\"ready\"}");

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
                            MqttManager &mqtt)
{
  if (commandQueue_ != nullptr)
  {
    QueuedRelayCommand command;
    while (xQueueReceive(commandQueue_, &command, 0) == pdTRUE)
      relays.applyManualCommand(command.channel, command.isOn, "BLE");
  }

  processBleEvents(mqtt);
  processWifiStatusEvents(mqtt);

  if (clientConnected_ != wasConnected_)
  {
    wasConnected_ = clientConnected_;
    updateRelayStates(relays, false);
    updateTelemetry(readings);
    updateLocalState(relays, false);
    updateConnectionState(mqtt.wifiConnected(), mqtt.cellularConnected(),
                          mqtt.connected(), false);
  }

  if (clientAuthenticated_ != wasAuthenticated_)
  {
    wasAuthenticated_ = clientAuthenticated_;
    if (wasAuthenticated_)
    {
      updateRelayStates(relays, true);
      updateLocalTelemetry(readings, true);
      updateTelemetry(readings);
      updateConnectionState(mqtt.wifiConnected(), mqtt.cellularConnected(),
                            mqtt.connected(), true);
    }
  }

  updateConnectionState(mqtt.wifiConnected(), mqtt.cellularConnected(),
                        mqtt.connected(), true);
  updateLocalState(relays, false);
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
  updateLocalState(relays, notify);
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
  updateLocalTelemetry(readings, false);
}

void BluetoothManager::updateLocalTelemetry(const SensorReadings &readings,
                                           bool forceNotify)
{
  if (localTelemetryCharacteristic_ == nullptr)
    return;

  char z1[16];
  char z2[16];
  char z3[16];
  char humidity[16];
  char mq137Voltage[16];
  const auto formatValue = [](char *output, size_t capacity, float value) {
    if (!isfinite(value))
      snprintf(output, capacity, "null");
    else
      snprintf(output, capacity, "%.1f", value);
  };
  formatValue(z1, sizeof(z1), readings.ds18b20_1);
  formatValue(z2, sizeof(z2), readings.ds18b20_2);
  formatValue(z3, sizeof(z3), readings.dhtTemperature);
  formatValue(humidity, sizeof(humidity), readings.humidity);
  formatValue(mq137Voltage, sizeof(mq137Voltage), readings.mq137Voltage);

  char value[128];
  snprintf(value, sizeof(value),
           "{\"z1\":%s,\"z2\":%s,\"z3\":%s,\"hum\":%s,\"nh3\":%s}",
           z1, z2, z3, humidity, mq137Voltage);
  const bool changed = strcmp(previousLocalTelemetry_, value) != 0;
  localTelemetryCharacteristic_->setValue(value);

  const unsigned long now = millis();
  const bool periodic =
      now - lastLocalTelemetryNotify_ >= LocalNotifyIntervalMs;
  if (clientAuthenticated_ && (forceNotify || changed || periodic))
  {
    localTelemetryCharacteristic_->notify(activeConnectionHandle_);
    lastLocalTelemetryNotify_ = now;
  }
  snprintf(previousLocalTelemetry_, sizeof(previousLocalTelemetry_), "%s", value);
}

void BluetoothManager::updateLocalState(const RelayController &relays,
                                        bool forceNotify)
{
  if (localStateCharacteristic_ == nullptr)
    return;

  char value[192];
  snprintf(value, sizeof(value),
           "{\"mode\":\"%s\",\"fan1\":%s,\"fan2\":%s,"
           "\"cooler\":%s,\"alarm\":%s}",
           relays.operatingMode(),
           relays.state(0) ? "true" : "false",
           relays.state(1) ? "true" : "false",
           relays.state(2) ? "true" : "false",
           relays.state(3) ? "true" : "false");
  const bool changed = strcmp(previousLocalState_, value) != 0;
  localStateCharacteristic_->setValue(value);

  const unsigned long now = millis();
  const bool periodic = now - lastLocalStateNotify_ >= LocalNotifyIntervalMs;
  if (clientAuthenticated_ && (forceNotify || changed || periodic))
  {
    localStateCharacteristic_->notify(activeConnectionHandle_);
    lastLocalStateNotify_ = now;
  }
  snprintf(previousLocalState_, sizeof(previousLocalState_), "%s", value);
}

void BluetoothManager::updateConnectionState(bool wifiConnected,
                                             bool cellularConnected,
                                             bool mqttConnected, bool notify)
{
  if (connectionCharacteristic_ == nullptr)
    return;

  char value[40];
  snprintf(value, sizeof(value), "WIFI=%u,GPRS=%u,MQTT=%u",
           wifiConnected ? 1 : 0, cellularConnected ? 1 : 0,
           mqttConnected ? 1 : 0);
  if (strcmp(previousConnectionValue_, value) == 0)
    return;

  connectionCharacteristic_->setValue(value);
  if (notify && clientAuthenticated_)
    connectionCharacteristic_->notify();
  snprintf(previousConnectionValue_, sizeof(previousConnectionValue_), "%s", value);
}

void BluetoothManager::processBleEvents(MqttManager &mqtt)
{
  if (bleQueueOverflowed_)
  {
    const uint16_t handle = bleQueueOverflowHandle_;
    const uint16_t transferId =
        hasProvisioningClientTransfer_ ? provisioningClientTransferId_ : 0;
    const bool transferWasActive = wifiTransfer_.active();
    bleQueueOverflowed_ = false;
    wifiTransfer_.cancel();
    if (transferWasActive && provisioningConnectionHandle_ == handle)
    {
      hasProvisioningClientTransfer_ = false;
      provisioningConnectionHandle_ = NoConnectionHandle;
    }
    sendProvisioningStatus(
        transferId, WifiProvisioningStatus::Error,
        WifiProvisioningError::QueueFull, handle, true);
  }

  BleEvent event = {};
  while (bleEventQueue_ != nullptr &&
         xQueueReceive(bleEventQueue_, &event, 0) == pdTRUE)
  {
    if (event.type == BleEventType::Disconnected)
    {
      const WifiProvisioningEvent disconnected = wifiTransfer_.disconnect();
      processProvisioningEvent(disconnected, event.connectionHandle, false, mqtt);
      if (provisioningConnectionHandle_ == event.connectionHandle)
      {
        hasProvisioningClientTransfer_ = false;
        provisioningConnectionHandle_ = NoConnectionHandle;
      }
      continue;
    }

    if (event.connectionHandle != activeConnectionHandle_)
      continue;

    if (event.type == BleEventType::OversizedWrite)
    {
      const uint16_t transferId =
          hasProvisioningClientTransfer_ ? provisioningClientTransferId_ : 0;
      const bool transferWasActive = wifiTransfer_.active();
      wifiTransfer_.cancel();
      sendProvisioningStatus(
          transferId,
          WifiProvisioningStatus::Error, WifiProvisioningError::InvalidLength,
          event.connectionHandle, true);
      if (transferWasActive &&
          provisioningConnectionHandle_ == event.connectionHandle)
      {
        hasProvisioningClientTransfer_ = false;
        provisioningConnectionHandle_ = NoConnectionHandle;
      }
      continue;
    }

    if (event.length == 5 && event.frame[0] == 1 && event.frame[1] == 1 &&
        mqtt.wifiProvisioningInProgress())
    {
      const uint16_t transferId = static_cast<uint16_t>(
          (event.frame[2] << 8) | event.frame[3]);
      sendProvisioningStatus(
          transferId, WifiProvisioningStatus::Error,
          WifiProvisioningError::ProvisioningBusy, event.connectionHandle, true);
      continue;
    }

    const WifiProvisioningEvent result =
        wifiTransfer_.processFrame(event.frame, event.length, millis());
    processProvisioningEvent(result, event.connectionHandle, true, mqtt);
  }

  const WifiProvisioningEvent expired = wifiTransfer_.expire(millis());
  processProvisioningEvent(expired, activeConnectionHandle_,
                           activeConnectionHandle_ != NoConnectionHandle, mqtt);
}

void BluetoothManager::processProvisioningEvent(
    const WifiProvisioningEvent &event, uint16_t connectionHandle, bool notify,
    MqttManager &mqtt)
{
  if (event.hasStatus)
  {
    if (event.status == WifiProvisioningStatus::Ready)
    {
      provisioningClientTransferId_ = event.transferId;
      provisioningConnectionHandle_ = connectionHandle;
      hasProvisioningClientTransfer_ = true;
    }
    sendProvisioningStatus(event.transferId, event.status, event.error,
                           connectionHandle, notify);
    if (event.status == WifiProvisioningStatus::Error &&
        event.transferAborted &&
        event.transferId == provisioningClientTransferId_)
    {
      hasProvisioningClientTransfer_ = false;
      provisioningConnectionHandle_ = NoConnectionHandle;
    }
  }

  if (event.hasCredentials)
  {
    if (connectionHandle != provisioningConnectionHandle_ ||
        event.transferId != provisioningClientTransferId_ ||
        !hasProvisioningClientTransfer_)
    {
      sendProvisioningStatus(event.transferId, WifiProvisioningStatus::Error,
                             WifiProvisioningError::UnknownTransfer,
                             connectionHandle, notify);
      return;
    }

    WifiCredentials credentials = event.credentials;
    mqtt.startWifiProvisioning(event.transferId, credentials);
    memset(&credentials, 0, sizeof(credentials));
  }
}

void BluetoothManager::sendProvisioningStatus(
    uint16_t transferId, WifiProvisioningStatus status,
    WifiProvisioningError error, uint16_t connectionHandle, bool notify)
{
  if (wifiProvisioningStatusCharacteristic_ == nullptr)
    return;

  char value[240];
  if (status == WifiProvisioningStatus::Error)
  {
    snprintf(value, sizeof(value),
             "{\"transferId\":%u,\"status\":\"error\",\"code\":\"%s\","
             "\"message\":\"%s\"}",
             static_cast<unsigned int>(transferId),
             wifiProvisioningErrorCode(error),
             wifiProvisioningErrorMessage(error));
  }
  else
  {
    snprintf(value, sizeof(value), "{\"transferId\":%u,\"status\":\"%s\"}",
             static_cast<unsigned int>(transferId),
             wifiProvisioningStatusName(status));
  }
  wifiProvisioningStatusCharacteristic_->setValue(value);
  if (notify && clientAuthenticated_ &&
      connectionHandle == activeConnectionHandle_)
    wifiProvisioningStatusCharacteristic_->notify(connectionHandle);
}

void BluetoothManager::processWifiStatusEvents(MqttManager &mqtt)
{
  WifiProvisioningStatusMessage event;
  while (mqtt.takeWifiProvisioningStatus(event))
  {
    const bool notifyCurrentClient =
        hasProvisioningClientTransfer_ &&
        event.transferId == provisioningClientTransferId_ &&
        provisioningConnectionHandle_ == activeConnectionHandle_;
    sendProvisioningStatus(event.transferId, event.status, event.error,
                           notifyCurrentClient ? provisioningConnectionHandle_
                                               : NoConnectionHandle,
                           notifyCurrentClient);
    if (!notifyCurrentClient)
      continue;

    if (event.status == WifiProvisioningStatus::Connected ||
        event.status == WifiProvisioningStatus::Error)
    {
      hasProvisioningClientTransfer_ = false;
      provisioningConnectionHandle_ = NoConnectionHandle;
    }
  }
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
