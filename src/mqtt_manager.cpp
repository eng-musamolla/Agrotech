#include "mqtt_manager.h"

#include "device_config.h"
#include "firmware_version.h"

#include <Arduino.h>
#include <Network.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

namespace agrotech
{
namespace
{

const unsigned long MqttRetryIntervalMs = 5000;
const unsigned long NtpRetryIntervalMs = 30000;
const unsigned long WifiRetryIntervalMs = 30000;
const unsigned long StatusReportIntervalMs = 30000;
const unsigned long RelayStateReportIntervalMs = 20000;
const unsigned long FirmwareCheckIntervalMs = 6UL * 60UL * 60UL * 1000UL;
const unsigned long TlsSocketTimeoutMs = 10000;
const unsigned long TlsHandshakeTimeoutSeconds = 15;
const time_t MinimumValidEpochSeconds = 1760000000;

bool isConfigured(const char *value, const char *placeholder)
{
  return value != nullptr && value[0] != '\0' && strcmp(value, placeholder) != 0;
}

bool wifiConfigured()
{
  return isConfigured(WIFI_SSID, "SET_WIFI_SSID") &&
         isConfigured(WIFI_PASSWORD, "SET_WIFI_PASSWORD");
}

bool buildTimeWifiCredentials(WifiCredentials &credentials)
{
  if (!wifiConfigured())
    return false;

  const size_t ssidLength = strlen(WIFI_SSID);
  const size_t passwordLength = strlen(WIFI_PASSWORD);
  if (ssidLength == 0 || ssidLength > WifiCredentials::MaxSsidBytes ||
      passwordLength > WifiCredentials::MaxPasswordBytes)
    return false;

  credentials = WifiCredentials();
  credentials.ssidLength = static_cast<uint8_t>(ssidLength);
  credentials.passwordLength = static_cast<uint8_t>(passwordLength);
  memcpy(credentials.ssid, WIFI_SSID, ssidLength);
  memcpy(credentials.password, WIFI_PASSWORD, passwordLength);
  return validWifiCredentials(credentials);
}

bool mqttConfigured()
{
  return isConfigured(MQTT_BROKER_HOST, "SET_MQTT_HOST") &&
         isConfigured(MQTT_USERNAME, "SET_MQTT_USERNAME") &&
         isConfigured(MQTT_PASSWORD, "SET_MQTT_PASSWORD") &&
         MQTT_ROOT_CA[0] != '\0';
}

} // namespace

MqttManager *MqttManager::activeManager_ = nullptr;

MqttManager::MqttManager() : mqttClient_(tlsClient_)
{
}

void MqttManager::begin(RelayController &relays)
{
  activeManager_ = this;
  relays_ = &relays;

  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  cellularManager_.begin();
  wifiCredentialStoreReady_ = wifiCredentialStore_.begin();
  if (!wifiCredentialStoreReady_)
  {
    Serial.println("Wi-Fi credential storage unavailable.");
  }
  else if (wifiCredentialStore_.load(activeWifiCredentials_))
  {
    storedWifiCredentials_ = true;
    Serial.println("Restored Wi-Fi credentials from non-volatile storage.");
  }

  // Use the hostname, not a resolved IP, so TLS can verify the certificate SAN.
  mqttClient_.setServer(MQTT_BROKER_HOST, MQTT_BROKER_PORT);
  mqttClient_.setCallback(dispatchMessage);
  mqttClient_.setBufferSize(1536);
  mqttClient_.setKeepAlive(45);
  mqttClient_.setSocketTimeout(5);
  tlsClient_.setTimeout(TlsSocketTimeoutMs);
  tlsClient_.setHandshakeTimeout(TlsHandshakeTimeoutSeconds);

  if (mqttConfigured())
    tlsClient_.setCACert(MQTT_ROOT_CA);
  else
  {
    Serial.println("MQTT configuration incomplete:");
    if (!isConfigured(MQTT_BROKER_HOST, "SET_MQTT_HOST"))
      Serial.println("- Set MQTT_BROKER_HOST in include/device_config.local.h.");
    if (!isConfigured(MQTT_USERNAME, "SET_MQTT_USERNAME"))
      Serial.println("- Set MQTT_USERNAME in include/device_config.local.h.");
    if (!isConfigured(MQTT_PASSWORD, "SET_MQTT_PASSWORD"))
      Serial.println("- Set MQTT_PASSWORD in include/device_config.local.h.");
    if (MQTT_ROOT_CA[0] == '\0')
      Serial.println("- Add the broker CA certificate PEM to MQTT_ROOT_CA in include/device_config.local.h.");
  }

  if (storedWifiCredentials_ || wifiConfigured())
  {
    maintainWifi();
  }
  else
  {
    Serial.println("Wi-Fi is not configured; provision credentials over authenticated BLE.");
  }
}

void MqttManager::loop()
{
  maintainWifi();
  const NetworkPath nextPath = cellularManager_.update(
      wifiConnected(),
      !wifiProvisioningAttempt_.active() && mqttConfigured());
  if (nextPath != networkPath_)
  {
    networkPath_ = nextPath;
    disconnectForNetworkChange();
  }
  maintainSystemTime();
  maintainMqtt();
  mqttClient_.loop();
  bool smsSent = false;
  if (cellularManager_.takeSmsTestResult(smsSent))
    queueSmsTestStatus(smsSent ? "sent" : "failed");
  if (pendingSmsTestStatus_[0] != '\0' && mqttClient_.connected())
  {
    char smsStatusTopic[112];
    snprintf(smsStatusTopic, sizeof(smsStatusTopic),
             "agrotech/%s/sms/status", MQTT_DEVICE_ID);
    if (mqttClient_.publish(smsStatusTopic, pendingSmsTestStatus_, false))
      pendingSmsTestStatus_[0] = '\0';
    else
      Serial.println("Failed to publish SMS test status.");
  }
  maintainFirmwareUpdates();
  if (mqttClient_.connected() &&
      millis() - lastRelayStateReport_ >= RelayStateReportIntervalMs)
  {
    lastRelayStateReport_ = millis();
    publishAllRelayStates();
  }
  if (mqttClient_.connected() &&
      millis() - lastStatusReport_ >= StatusReportIntervalMs)
    publishOnlineStatus();
}

void MqttManager::setLatestReadings(const SensorReadings &readings)
{
  latestReadings_ = readings;
}

bool MqttManager::wifiConnected() const
{
  return WiFi.status() == WL_CONNECTED;
}

bool MqttManager::cellularConnected() const
{
  return cellularManager_.connected();
}

bool MqttManager::internetConnected() const
{
  return networkPath_ != NetworkPath::Offline;
}

bool MqttManager::cellularPathActive() const
{
  return networkPath_ == NetworkPath::Cellular;
}

const char *MqttManager::networkPathName() const
{
  switch (networkPath_)
  {
  case NetworkPath::Wifi:
    return "WiFi";
  case NetworkPath::Cellular:
    return "GPRS";
  case NetworkPath::Offline:
  default:
    return "offline";
  }
}

const char *MqttManager::cellularStatusName() const
{
  return cellularManager_.statusName();
}

bool MqttManager::connected()
{
  return mqttClient_.connected();
}

bool MqttManager::startWifiProvisioning(
    uint16_t transferId, const WifiCredentials &credentials)
{
  if (!validWifiCredentials(credentials))
  {
    queueWifiProvisioningStatus(transferId, WifiProvisioningStatus::Error,
                                WifiProvisioningError::InvalidCredentials);
    return false;
  }
  if (wifiProvisioningAttempt_.active())
  {
    queueWifiProvisioningStatus(transferId, WifiProvisioningStatus::Error,
                                WifiProvisioningError::ProvisioningBusy);
    return false;
  }
  if (!wifiCredentialStoreReady_)
  {
    queueWifiProvisioningStatus(transferId, WifiProvisioningStatus::Error,
                                WifiProvisioningError::StorageFailed);
    return false;
  }

  WifiCredentials previous;
  bool hasPrevious = storedWifiCredentials_;
  if (storedWifiCredentials_)
    previous = activeWifiCredentials_;
  else
    hasPrevious = buildTimeWifiCredentials(previous);

  if (!wifiProvisioningAttempt_.begin(transferId, credentials, previous,
                                     hasPrevious, millis()))
  {
    queueWifiProvisioningStatus(transferId, WifiProvisioningStatus::Error,
                                WifiProvisioningError::InvalidCredentials);
    return false;
  }

  WiFi.disconnect(false, false);
  WiFi.begin(credentials.ssid, credentials.password);
  wifiConnectionStarted_ = true;
  queueWifiProvisioningStatus(transferId, WifiProvisioningStatus::Connecting);
  return true;
}

bool MqttManager::takeWifiProvisioningStatus(
    WifiProvisioningStatusMessage &status)
{
  if (provisioningStatusCount_ == 0)
    return false;

  status = provisioningStatuses_[provisioningStatusHead_];
  provisioningStatusHead_ =
      static_cast<uint8_t>((provisioningStatusHead_ + 1) %
                           (sizeof(provisioningStatuses_) /
                            sizeof(provisioningStatuses_[0])));
  --provisioningStatusCount_;
  return true;
}

bool MqttManager::wifiProvisioningInProgress() const
{
  return wifiProvisioningAttempt_.active();
}

bool MqttManager::takeFirmwareManifest(char *payload, size_t capacity)
{
  if (!firmwareManifestPending_ || payload == nullptr)
    return false;

  const size_t length = strlen(firmwareManifestPayload_);
  if (capacity <= length)
    return false;

  memcpy(payload, firmwareManifestPayload_, length + 1);
  firmwareManifestPayload_[0] = '\0';
  firmwareManifestPending_ = false;
  return true;
}

void MqttManager::publishFirmwareUpdateStatus(const char *status)
{
  if (status == nullptr || status[0] == '\0')
    return;

  if (!mqttClient_.connected())
  {
    snprintf(pendingFirmwareStatus_, sizeof(pendingFirmwareStatus_), "%s",
             status);
    return;
  }

  char topic[112];
  snprintf(topic, sizeof(topic), "agrotech/%s/firmware/status",
           MQTT_DEVICE_ID);
  if (!mqttClient_.publish(topic, status, false))
  {
    snprintf(pendingFirmwareStatus_, sizeof(pendingFirmwareStatus_), "%s",
             status);
    Serial.println("Failed to publish firmware update status.");
  }
}

void MqttManager::disconnectForFirmwareUpdate()
{
  if (mqttClient_.connected())
    mqttClient_.disconnect();
  firmwareCheckStarted_ = false;
}

void MqttManager::disconnectForNetworkChange()
{
  if (mqttClient_.connected())
    mqttClient_.disconnect();
  firmwareCheckStarted_ = false;
  Serial.printf("MQTT reconnecting over %s.\n", networkPathName());
}

void MqttManager::queueWifiProvisioningStatus(
    uint16_t transferId, WifiProvisioningStatus status,
    WifiProvisioningError error)
{
  const uint8_t capacity =
      static_cast<uint8_t>(sizeof(provisioningStatuses_) /
                           sizeof(provisioningStatuses_[0]));
  if (provisioningStatusCount_ >= capacity)
  {
    Serial.println("Wi-Fi provisioning status queue full.");
    return;
  }

  const uint8_t index = static_cast<uint8_t>(
      (provisioningStatusHead_ + provisioningStatusCount_) % capacity);
  provisioningStatuses_[index].transferId = transferId;
  provisioningStatuses_[index].status = status;
  provisioningStatuses_[index].error = error;
  ++provisioningStatusCount_;
}

void MqttManager::makeRelayTopic(char *topic, size_t topicSize, size_t channel,
                                 const char *suffix) const
{
  snprintf(topic, topicSize, "agrotech/%s/relay/%u/%s",
           MQTT_DEVICE_ID, static_cast<unsigned int>(channel + 1), suffix);
}

void MqttManager::makeConfigTopic(char *topic, size_t topicSize) const
{
  snprintf(topic, topicSize, "agrotech/%s/config", MQTT_DEVICE_ID);
}

void MqttManager::publishRelayState(size_t channel, bool isOn)
{
  if (channel >= RelayController::Count || !mqttClient_.connected())
    return;

  char topic[128];
  makeRelayTopic(topic, sizeof(topic), channel, "state");
  if (!mqttClient_.publish(topic, isOn ? "ON" : "OFF", true))
    Serial.printf("Failed to publish state for relay %u.\n",
                  static_cast<unsigned int>(channel + 1));
}

void MqttManager::publishAllRelayStates()
{
  if (relays_ == nullptr)
    return;

  relays_->reportAllStates(false);
  for (size_t channel = 0; channel < RelayController::Count; ++channel)
    publishRelayState(channel, relays_->state(channel));
}

void MqttManager::publishOnlineStatus()
{
  if (!mqttClient_.connected())
    return;

  lastStatusReport_ = millis();
  char statusTopic[96];
  snprintf(statusTopic, sizeof(statusTopic), "agrotech/%s/status", MQTT_DEVICE_ID);
  if (!mqttClient_.publish(statusTopic, "online", true))
  {
    Serial.println("Failed to publish device online status.");
    return;
  }
}

void MqttManager::publishTelemetry(const SensorReadings &readings)
{
  if (!mqttClient_.connected())
  {
    const unsigned long now = millis();
    if (now - lastTelemetrySkipLog_ >= 10000)
    {
      Serial.println("Telemetry not sent: MQTT is disconnected.");
      lastTelemetrySkipLog_ = now;
    }
    return;
  }

  char dhtTemperatureText[16];
  char humidityText[16];
  char temperature1Text[16];
  char temperature2Text[16];
  char mq137VoltageText[16];
  char nh3PpmText[16];

  if (isnan(readings.dhtTemperature))
    strcpy(dhtTemperatureText, "null");
  else
    snprintf(dhtTemperatureText, sizeof(dhtTemperatureText), "%.1f",
             readings.dhtTemperature);

  if (isnan(readings.humidity))
    strcpy(humidityText, "null");
  else
    snprintf(humidityText, sizeof(humidityText), "%.1f", readings.humidity);

  if (isnan(readings.ds18b20_1))
    strcpy(temperature1Text, "null");
  else
    snprintf(temperature1Text, sizeof(temperature1Text), "%.1f",
             readings.ds18b20_1);

  if (isnan(readings.ds18b20_2))
    strcpy(temperature2Text, "null");
  else
    snprintf(temperature2Text, sizeof(temperature2Text), "%.1f",
             readings.ds18b20_2);

  if (isnan(readings.mq137Voltage))
    strcpy(mq137VoltageText, "null");
  else
    snprintf(mq137VoltageText, sizeof(mq137VoltageText), "%.3f",
             readings.mq137Voltage);

  if (isnan(readings.nh3Ppm))
    strcpy(nh3PpmText, "null");
  else
    snprintf(nh3PpmText, sizeof(nh3PpmText), "%.1f", readings.nh3Ppm);

  char payload[256];
  snprintf(payload, sizeof(payload),
           "{\"dht_temp_c\":%s,\"humidity_pct\":%s,"
           "\"ds18b20_1_c\":%s,\"ds18b20_2_c\":%s,"
           "\"mq137_voltage_v\":%s,\"nh3\":%s,\"nh3_ppm\":%s}",
           dhtTemperatureText, humidityText, temperature1Text,
           temperature2Text, mq137VoltageText, mq137VoltageText,
           nh3PpmText);

  char topic[96];
  snprintf(topic, sizeof(topic), "agrotech/%s/telemetry", MQTT_DEVICE_ID);
  if (!mqttClient_.publish(topic, payload, false))
  {
    Serial.println("Failed to publish sensor telemetry.");
    return;
  }

  Serial.print("Telemetry published to ");
  Serial.print(topic);
  Serial.print(": ");
  Serial.println(payload);
}

void MqttManager::queueSmsTestStatus(const char *status)
{
  if (status == nullptr || status[0] == '\0')
    return;

  snprintf(pendingSmsTestStatus_, sizeof(pendingSmsTestStatus_), "%s", status);
}

bool MqttManager::requestSmsTest()
{
  if (!cellularManager_.requestSmsTest(AGROTECH_SMS_TEST_NUMBER))
  {
    Serial.println("SMS test request rejected: check SIM800L/APN and local recipient configuration.");
    queueSmsTestStatus("rejected");
    return false;
  }

  queueSmsTestStatus("requested");
  return true;
}

void MqttManager::maintainWifi()
{
  const bool connectedNow = wifiConnected();
  if (connectedNow && !wifiWasConnected_)
  {
    wifiConnectionStarted_ = false;
    Serial.print("Wi-Fi connected; IPv4 address: ");
    Serial.println(WiFi.localIP());
  }
  else if (!connectedNow && wifiWasConnected_)
  {
    wifiConnectionStarted_ = false;
    Serial.println("Wi-Fi disconnected.");
  }
  wifiWasConnected_ = connectedNow;

  if (wifiProvisioningAttempt_.active())
  {
    const WifiProvisioningAttempt::Progress progress =
        wifiProvisioningAttempt_.update(connectedNow, millis());
    if (progress == WifiProvisioningAttempt::Progress::CandidateConnected)
    {
      const uint16_t transferId = wifiProvisioningAttempt_.transferId();
      if (!wifiCredentialStore_.save(wifiProvisioningAttempt_.candidate()))
      {
        failWifiProvisioning(WifiProvisioningError::StorageFailed);
        return;
      }

      activeWifiCredentials_ = wifiProvisioningAttempt_.candidate();
      storedWifiCredentials_ = true;
      wifiProvisioningAttempt_.reset();
      queueWifiProvisioningStatus(transferId, WifiProvisioningStatus::Saved);
      queueWifiProvisioningStatus(transferId, WifiProvisioningStatus::Connected);
      return;
    }
    if (progress == WifiProvisioningAttempt::Progress::ConnectionTimedOut)
    {
      failWifiProvisioning(WifiProvisioningError::ConnectionFailed);
      return;
    }
    return;
  }

  if ((!storedWifiCredentials_ && !wifiConfigured()) || connectedNow)
    return;

  const unsigned long now = millis();
  if (wifiConnectionStarted_)
  {
    if (now - lastWifiAttempt_ < WifiRetryIntervalMs)
      return;
    wifiConnectionStarted_ = false;
  }

  if (lastWifiAttempt_ != 0 &&
      now - lastWifiAttempt_ < WifiRetryIntervalMs)
    return;

  Serial.println("Connecting to Wi-Fi...");
  beginWifiWithCurrentCredentials();
}

void MqttManager::beginWifiWithCurrentCredentials()
{
  lastWifiAttempt_ = millis();
  if (storedWifiCredentials_)
  {
    wifiConnectionStarted_ = true;
    WiFi.begin(activeWifiCredentials_.ssid, activeWifiCredentials_.password);
  }
  else if (wifiConfigured())
  {
    wifiConnectionStarted_ = true;
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  }
}

void MqttManager::failWifiProvisioning(WifiProvisioningError error)
{
  const uint16_t transferId = wifiProvisioningAttempt_.transferId();
  wifiProvisioningAttempt_.reset();
  WiFi.disconnect(false, false);
  if (storedWifiCredentials_ || wifiConfigured())
  {
    beginWifiWithCurrentCredentials();
  }
  queueWifiProvisioningStatus(transferId, WifiProvisioningStatus::Error, error);
}

void MqttManager::maintainSystemTime()
{
  if (!internetConnected())
    return;

  const time_t currentTime = time(nullptr);
  if (currentTime >= MinimumValidEpochSeconds)
  {
    if (!timeSynchronized_)
    {
      timeSynchronized_ = true;
      struct tm utcTime;
      gmtime_r(&currentTime, &utcTime);
      Serial.printf("System time synchronized (UTC): %04d-%02d-%02d %02d:%02d:%02d.\n",
                    utcTime.tm_year + 1900, utcTime.tm_mon + 1, utcTime.tm_mday,
                    utcTime.tm_hour, utcTime.tm_min, utcTime.tm_sec);
    }
    return;
  }

  timeSynchronized_ = false;
  const unsigned long now = millis();
  if (lastNtpAttempt_ != 0 && now - lastNtpAttempt_ < NtpRetryIntervalMs)
    return;

  lastNtpAttempt_ = now == 0 ? 1 : now;
  Serial.println("Requesting system time from NTP; MQTT TLS will wait for sync.");
  configTime(0, 0, "pool.ntp.org", "time.cloudflare.com", "time.google.com");
}

void MqttManager::maintainMqtt()
{
  if (!internetConnected() || !timeSynchronized_ ||
      !mqttConfigured() || mqttClient_.connected())
    return;

  const unsigned long now = millis();
  if (now - lastMqttAttempt_ < MqttRetryIntervalMs)
    return;

  lastMqttAttempt_ = now;
  const bool cellularPath = cellularPathActive();
  mqttClient_.setSocketTimeout(cellularPath ? 15 : 5);
  mqttClient_.setKeepAlive(cellularPath ? 90 : 45);
  tlsClient_.setTimeout(cellularPath ? 30000 : TlsSocketTimeoutMs);
  tlsClient_.setHandshakeTimeout(
      cellularPath ? 60 : TlsHandshakeTimeoutSeconds);

  char statusTopic[96];
  snprintf(statusTopic, sizeof(statusTopic), "agrotech/%s/status", MQTT_DEVICE_ID);

  IPAddress brokerAddress;
  if (Network.hostByName(MQTT_BROKER_HOST, brokerAddress) != 1)
  {
    Serial.printf("MQTT DNS lookup failed for %s.\n", MQTT_BROKER_HOST);
    return;
  }
  Serial.print("MQTT broker IPv4 address: ");
  Serial.println(brokerAddress);
  Serial.printf("ESP32 system epoch before TLS: %ld\n",
                static_cast<long>(time(nullptr)));
  Serial.printf("Internal heap before TLS: free=%u, largest block=%u bytes.\n",
                static_cast<unsigned int>(ESP.getFreeHeap()),
                static_cast<unsigned int>(
                    heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)));

  Serial.printf("Connecting to MQTT broker %s:%u...\n",
                MQTT_BROKER_HOST, static_cast<unsigned int>(MQTT_BROKER_PORT));
  if (!mqttClient_.connect(MQTT_DEVICE_ID, MQTT_USERNAME, MQTT_PASSWORD,
                           statusTopic, 1, true, "offline"))
  {
    Serial.printf("MQTT connection failed, state=%d\n", mqttClient_.state());
    char tlsError[128] = {};
    const int tlsErrorCode = tlsClient_.lastError(tlsError, sizeof(tlsError));
    Serial.printf("TLS/socket error: %d (%s)\n", tlsErrorCode, tlsError);
    return;
  }

  char commandTopic[96];
  snprintf(commandTopic, sizeof(commandTopic),
           "agrotech/%s/relay/+/set", MQTT_DEVICE_ID);
  if (!mqttClient_.subscribe(commandTopic, 1))
  {
    Serial.println("Failed to subscribe to relay command topic.");
    mqttClient_.disconnect();
    return;
  }

  char configTopic[96];
  makeConfigTopic(configTopic, sizeof(configTopic));
  if (!mqttClient_.subscribe(configTopic, 1))
  {
    Serial.println("Failed to subscribe to server relay config.");
    mqttClient_.disconnect();
    return;
  }

  char firmwareManifestTopic[112];
  snprintf(firmwareManifestTopic, sizeof(firmwareManifestTopic),
           "agrotech/%s/firmware/manifest", MQTT_DEVICE_ID);
  if (!mqttClient_.subscribe(firmwareManifestTopic, 1))
  {
    Serial.println("Failed to subscribe to firmware manifests.");
    mqttClient_.disconnect();
    return;
  }

  char firmwareNotifyTopic[112];
  snprintf(firmwareNotifyTopic, sizeof(firmwareNotifyTopic),
           "agrotech/%s/firmware/notify", MQTT_DEVICE_ID);
  if (!mqttClient_.subscribe(firmwareNotifyTopic, 1))
  {
    Serial.println("Failed to subscribe to firmware update notifications.");
    mqttClient_.disconnect();
    return;
  }

  char smsTestTopic[112];
  snprintf(smsTestTopic, sizeof(smsTestTopic), "agrotech/%s/sms/test",
           MQTT_DEVICE_ID);
  if (!mqttClient_.subscribe(smsTestTopic, 1))
  {
    Serial.println("Failed to subscribe to SMS test requests.");
    mqttClient_.disconnect();
    return;
  }

  publishOnlineStatus();
  publishAllRelayStates();
  lastRelayStateReport_ = millis();
  firmwareCheckStarted_ = false;
  Serial.println("MQTT connected; relay command subscription active.");
  Serial.print("Listening for relay commands on ");
  Serial.println(commandTopic);
  Serial.print("Listening for relay config on ");
  Serial.println(configTopic);
  Serial.print("Listening for SMS test requests on ");
  Serial.println(smsTestTopic);
}

void MqttManager::acknowledgeConfig(const char *status)
{
  if (!mqttClient_.connected())
    return;

  char topic[96];
  snprintf(topic, sizeof(topic), "agrotech/%s/config/ack", MQTT_DEVICE_ID);
  if (!mqttClient_.publish(topic, status, false))
    Serial.println("Failed to publish config acknowledgement.");
}

void MqttManager::dispatchMessage(char *topic, uint8_t *payload, unsigned int length)
{
  if (activeManager_ != nullptr)
    activeManager_->handleMessage(topic, payload, length);
}

void MqttManager::handleMessage(char *topic, uint8_t *payload, unsigned int length)
{
  char smsTestTopic[112];
  snprintf(smsTestTopic, sizeof(smsTestTopic), "agrotech/%s/sms/test",
           MQTT_DEVICE_ID);
  if (strcmp(topic, smsTestTopic) == 0)
  {
    if (length != 4 || memcmp(payload, "SEND", 4) != 0)
    {
      Serial.println("Rejected SMS test request: expected SEND.");
      queueSmsTestStatus("rejected");
      return;
    }

    requestSmsTest();
    return;
  }

  char firmwareManifestTopic[112];
  snprintf(firmwareManifestTopic, sizeof(firmwareManifestTopic),
           "agrotech/%s/firmware/manifest", MQTT_DEVICE_ID);
  if (strcmp(topic, firmwareManifestTopic) == 0)
  {
    if (firmwareManifestPending_)
    {
      Serial.println("Ignored firmware manifest: one is already pending.");
      return;
    }
    if (length == 0 || length >= sizeof(firmwareManifestPayload_))
    {
      Serial.println("Rejected firmware manifest: invalid payload length.");
      return;
    }
    memcpy(firmwareManifestPayload_, payload, length);
    firmwareManifestPayload_[length] = '\0';
    firmwareManifestPending_ = true;
    return;
  }

  char firmwareNotifyTopic[112];
  snprintf(firmwareNotifyTopic, sizeof(firmwareNotifyTopic),
           "agrotech/%s/firmware/notify", MQTT_DEVICE_ID);
  if (strcmp(topic, firmwareNotifyTopic) == 0)
  {
    if (length == 5 && memcmp(payload, "check", 5) == 0)
      firmwareCheckRequested_ = true;
    else
      Serial.println("Rejected firmware notification: expected 'check'.");
    return;
  }

  char configTopic[96];
  makeConfigTopic(configTopic, sizeof(configTopic));
  if (strcmp(topic, configTopic) == 0)
  {
    const bool accepted = relays_ != nullptr &&
                          relays_->applyConfigJson(payload, length);
    if (accepted)
      relays_->evaluateAutomation(latestReadings_);
    acknowledgeConfig(accepted ? "accepted" : "rejected");
    return;
  }

  char expectedTopic[128];
  for (size_t channel = 0; channel < RelayController::Count; ++channel)
  {
    makeRelayTopic(expectedTopic, sizeof(expectedTopic), channel, "set");
    if (strcmp(topic, expectedTopic) != 0)
      continue;

    char command[8];
    if (length == 0 || length >= sizeof(command))
    {
      Serial.println("Rejected relay command: invalid length.");
      return;
    }

    memcpy(command, payload, length);
    command[length] = '\0';
    if (strcmp(command, "ON") == 0)
      relays_->applyManualCommand(channel, true, "MQTT");
    else if (strcmp(command, "OFF") == 0)
      relays_->applyManualCommand(channel, false, "MQTT");
    else
      Serial.println("Rejected relay command: expected ON or OFF.");
    return;
  }

  Serial.println("Ignored MQTT message for an unknown relay topic.");
}

void MqttManager::maintainFirmwareUpdates()
{
  if (!mqttClient_.connected())
  {
    firmwareCheckStarted_ = false;
    return;
  }

  if (pendingFirmwareStatus_[0] != '\0')
  {
    char statusTopic[112];
    snprintf(statusTopic, sizeof(statusTopic), "agrotech/%s/firmware/status",
             MQTT_DEVICE_ID);
    if (mqttClient_.publish(statusTopic, pendingFirmwareStatus_, false))
      pendingFirmwareStatus_[0] = '\0';
  }

  const unsigned long now = millis();
  if (!firmwareCheckRequested_ && firmwareCheckStarted_ &&
      now - lastFirmwareCheck_ < FirmwareCheckIntervalMs)
    return;

  char checkTopic[112];
  snprintf(checkTopic, sizeof(checkTopic), "agrotech/%s/firmware/check",
           MQTT_DEVICE_ID);
  char payload[128];
  snprintf(payload, sizeof(payload),
           "{\"version\":\"%s\",\"target\":\"%s\"}",
           AGROTECH_FIRMWARE_VERSION, AGROTECH_FIRMWARE_TARGET);
  if (!mqttClient_.publish(checkTopic, payload, false))
  {
    Serial.println("Failed to publish firmware update check.");
    return;
  }

  firmwareCheckRequested_ = false;
  firmwareCheckStarted_ = true;
  lastFirmwareCheck_ = now;
}

} // namespace agrotech
