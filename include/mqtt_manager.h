#pragma once

#include "app_types.h"
#include "cellular_manager.h"
#include "relay_controller.h"
#include "wifi_provisioning.h"

#include <PubSubClient.h>
#include <WiFiClientSecure.h>
#include <stddef.h>

namespace agrotech
{

class MqttManager
{
public:
  MqttManager();
  void begin(RelayController &relays);
  void loop();
  void setLatestReadings(const SensorReadings &readings);
  bool wifiConnected() const;
  bool cellularConnected() const;
  bool internetConnected() const;
  bool cellularPathActive() const;
  const char *networkPathName() const;
  const char *cellularStatusName() const;
  bool connected();
  bool startWifiProvisioning(uint16_t transferId,
                             const WifiCredentials &credentials);
  bool takeWifiProvisioningStatus(WifiProvisioningStatusMessage &status);
  bool wifiProvisioningInProgress() const;
  bool takeFirmwareManifest(char *payload, size_t capacity);
  void publishFirmwareUpdateStatus(const char *status);
  void disconnectForFirmwareUpdate();
  void publishRelayState(size_t channel, bool isOn);
  void publishAllRelayStates();
  void publishTelemetry(const SensorReadings &readings);
  bool requestSmsTest();

private:
  static void dispatchMessage(char *topic, uint8_t *payload, unsigned int length);
  void handleMessage(char *topic, uint8_t *payload, unsigned int length);
  void maintainWifi();
  void maintainSystemTime();
  void maintainMqtt();
  void maintainFirmwareUpdates();
  void disconnectForNetworkChange();
  void beginWifiWithCurrentCredentials();
  void failWifiProvisioning(WifiProvisioningError error);
  void queueWifiProvisioningStatus(uint16_t transferId,
                                   WifiProvisioningStatus status,
                                   WifiProvisioningError error =
                                       WifiProvisioningError::None);
  void queueSmsTestStatus(const char *status);
  void publishOnlineStatus();
  void acknowledgeConfig(const char *status);
  void makeRelayTopic(char *topic, size_t topicSize, size_t channel,
                      const char *suffix) const;
  void makeConfigTopic(char *topic, size_t topicSize) const;

  static MqttManager *activeManager_;
  WiFiClientSecure tlsClient_;
  PubSubClient mqttClient_;
  CellularManager cellularManager_;
  NetworkPath networkPath_ = NetworkPath::Offline;
  RelayController *relays_ = nullptr;
  WifiCredentialStore wifiCredentialStore_;
  WifiCredentials activeWifiCredentials_;
  WifiProvisioningAttempt wifiProvisioningAttempt_;
  WifiProvisioningStatusMessage provisioningStatuses_[16];
  uint8_t provisioningStatusHead_ = 0;
  uint8_t provisioningStatusCount_ = 0;
  SensorReadings latestReadings_;
  char firmwareManifestPayload_[1024] = {};
  char pendingFirmwareStatus_[96] = {};
  char pendingSmsTestStatus_[16] = {};
  unsigned long lastNtpAttempt_ = 0;
  unsigned long lastMqttAttempt_ = 0;
  unsigned long lastStatusReport_ = 0;
  unsigned long lastRelayStateReport_ = 0;
  unsigned long lastTelemetrySkipLog_ = 0;
  unsigned long lastFirmwareCheck_ = 0;
  unsigned long lastWifiAttempt_ = 0;
  bool wifiWasConnected_ = false;
  bool wifiConnectionStarted_ = false;
  bool timeSynchronized_ = false;
  bool storedWifiCredentials_ = false;
  bool wifiCredentialStoreReady_ = false;
  bool firmwareManifestPending_ = false;
  bool firmwareCheckRequested_ = true;
  bool firmwareCheckStarted_ = false;
};

} // namespace agrotech
