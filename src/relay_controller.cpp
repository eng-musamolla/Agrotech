#include "relay_controller.h"

#include <ArduinoJson.h>
#include <Arduino.h>
#include <math.h>
#include <string.h>

namespace agrotech
{
namespace
{

const uint8_t RelayPins[RelayController::Count] = {14, 27, 26, 25};
const char *SensorNames[] = {
    "dht_temp_c",
    "humidity_pct",
    "ds18b20_1_c",
    "ds18b20_2_c"};

} // namespace

void RelayController::begin()
{
  for (size_t channel = 0; channel < Count; ++channel)
  {
    digitalWrite(RelayPins[channel], HIGH);
    pinMode(RelayPins[channel], OUTPUT);
  }
  Serial.println("Relays initialized OFF (active LOW).");
}

void RelayController::setStateCallback(StateCallback callback)
{
  stateCallback_ = callback;
}

void RelayController::evaluateAutomation(const SensorReadings &readings)
{
  for (size_t channel = 0; channel < Count; ++channel)
  {
    const Config &config = configs_[channel];
    if (!config.configured)
      continue;

    if (!config.enabled)
    {
      manualOverrides_[channel] = false;
      setState(channel, false);
      continue;
    }

    if (manualOverrides_[channel])
      continue;

    if (!config.automatic)
    {
      setState(channel, config.manualState);
      continue;
    }

    const float value = readings.value(config.sensorIndex);
    if (isnan(value))
    {
      setState(channel, false);
      continue;
    }

    if (value >= config.onAbove)
      setState(channel, true);
    else if (value <= config.offBelow)
      setState(channel, false);
  }
}

bool RelayController::parseConfig(JsonObjectConst object, Config &config)
{
  if (!object["enabled"].is<bool>())
    return false;

  const char *mode = object["mode"] | "";
  config.enabled = object["enabled"].as<bool>();
  config.configured = true;

  if (strcmp(mode, "manual") == 0)
  {
    const char *state = object["state"] | "";
    if (strcmp(state, "ON") != 0 && strcmp(state, "OFF") != 0)
      return false;

    config.automatic = false;
    config.manualState = strcmp(state, "ON") == 0;
    return true;
  }

  if (strcmp(mode, "auto") != 0)
    return false;

  const char *sensor = object["sensor"] | "";
  bool sensorFound = false;
  for (size_t index = 0; index < sizeof(SensorNames) / sizeof(SensorNames[0]); ++index)
  {
    if (strcmp(sensor, SensorNames[index]) == 0)
    {
      config.sensorIndex = static_cast<uint8_t>(index);
      sensorFound = true;
      break;
    }
  }

  if (!sensorFound || !object["on_above"].is<float>() ||
      !object["off_below"].is<float>())
    return false;

  config.onAbove = object["on_above"].as<float>();
  config.offBelow = object["off_below"].as<float>();
  if (!isfinite(config.onAbove) || !isfinite(config.offBelow) ||
      config.onAbove <= config.offBelow)
    return false;

  config.automatic = true;
  return true;
}

bool RelayController::applyConfigJson(const uint8_t *payload, size_t length)
{
  StaticJsonDocument<768> document;
  const DeserializationError error = deserializeJson(document, payload, length);
  if (error)
  {
    Serial.printf("Rejected relay config: invalid JSON (%s).\n", error.c_str());
    return false;
  }

  JsonArrayConst relays = document["relays"].as<JsonArrayConst>();
  if (relays.isNull() || relays.size() != Count)
  {
    Serial.println("Rejected relay config: expected exactly four relay entries.");
    return false;
  }

  Config staged[Count] = {};
  for (size_t channel = 0; channel < Count; ++channel)
  {
    if (!parseConfig(relays[channel].as<JsonObjectConst>(), staged[channel]))
    {
      Serial.printf("Rejected relay config: invalid settings for relay %u.\n",
                    static_cast<unsigned int>(channel + 1));
      return false;
    }
  }

  for (size_t channel = 0; channel < Count; ++channel)
  {
    configs_[channel] = staged[channel];
    manualOverrides_[channel] = false;
  }

  Serial.println("Relay config accepted from server.");
  return true;
}

void RelayController::applyManualCommand(size_t channel, bool isOn, const char *source)
{
  if (channel >= Count)
    return;

  if (!configs_[channel].configured || !configs_[channel].enabled)
  {
    Serial.printf("Rejected %s relay %u command: relay is not enabled by server config.\n",
                  source, static_cast<unsigned int>(channel + 1));
    return;
  }

  manualOverrides_[channel] = configs_[channel].automatic;
  if (!configs_[channel].automatic)
    configs_[channel].manualState = isOn;
  setState(channel, isOn, true);
}

bool RelayController::state(size_t channel) const
{
  return channel < Count && states_[channel];
}

void RelayController::setState(size_t channel, bool isOn, bool forceReport)
{
  if (channel >= Count)
    return;

  const bool changed = states_[channel] != isOn;
  if (!changed && !forceReport)
    return;

  states_[channel] = isOn;
  digitalWrite(RelayPins[channel], isOn ? LOW : HIGH);
  if (stateCallback_ != nullptr)
    stateCallback_(channel, isOn);

  Serial.printf("Relay %u: %s%s\n", static_cast<unsigned int>(channel + 1),
                isOn ? "ON" : "OFF",
                changed ? "" : " (state confirmed)");
}

} // namespace agrotech
