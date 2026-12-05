#pragma once

#include "app_types.h"
#include "relay_controller.h"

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
  bool connected();
  void publishRelayState(size_t channel, bool isOn);
  void publishAllRelayStates();
  void publishTelemetry(const SensorReadings &readings);

private:
  static void dispatchMessage(char *topic, uint8_t *payload, unsigned int length);
  void handleMessage(char *topic, uint8_t *payload, unsigned int length);
  void maintainWifi();
  void maintainSystemTime();
  void maintainMqtt();
  void publishOnlineStatus();
  void acknowledgeConfig(const char *status);
  void makeRelayTopic(char *topic, size_t topicSize, size_t channel,
                      const char *suffix) const;
  void makeConfigTopic(char *topic, size_t topicSize) const;

  static MqttManager *activeManager_;
  WiFiClientSecure tlsClient_;
  PubSubClient mqttClient_;
  RelayController *relays_ = nullptr;
  SensorReadings latestReadings_;
  unsigned long lastWifiAttempt_ = 0;
  unsigned long lastNtpAttempt_ = 0;
  unsigned long lastMqttAttempt_ = 0;
  unsigned long lastStatusReport_ = 0;
  unsigned long lastRelayStateReport_ = 0;
  unsigned long lastTelemetrySkipLog_ = 0;
  bool wifiWasConnected_ = false;
  bool timeSynchronized_ = false;
};

} // namespace agrotech
