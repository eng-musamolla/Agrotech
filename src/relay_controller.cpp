#include "relay_controller.h"

#include <ArduinoJson.h>
#include <Arduino.h>
#include <math.h>
#include <string.h>

namespace agrotech
{
const size_t RelayController::ConfigPayloadCapacity;

namespace
{

const uint8_t RelayPins[RelayController::Count] = {14, 27, 26, 25};
const size_t MaxConfigPayloadBytes = RelayController::ConfigPayloadCapacity;
const uint32_t ConfigRecordMagic = 0x524C5943;
const uint16_t ConfigRecordVersion = 1;
const char *SensorNames[] = {
    "dht_temp_c",
    "humidity_pct",
    "ds18b20_1_c",
    "ds18b20_2_c",
    "mq137_voltage_v"};

#pragma pack(push, 1)
struct ConfigRecord
{
  uint32_t magic;
  uint32_t sequence;
  uint16_t version;
  uint16_t length;
  uint8_t payload[MaxConfigPayloadBytes];
  uint32_t checksum;
};
#pragma pack(pop)

uint32_t checksum(const uint8_t *data, size_t length)
{
  uint32_t crc = 0xFFFFFFFF;
  for (size_t index = 0; index < length; ++index)
  {
    crc ^= data[index];
    for (uint8_t bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ ((crc & 1) ? 0xEDB88320 : 0);
  }
  return ~crc;
}

bool sequenceIsNewer(uint32_t candidate, uint32_t current)
{
  return static_cast<int32_t>(candidate - current) > 0;
}

} // namespace

void RelayController::begin()
{
  for (size_t channel = 0; channel < Count; ++channel)
  {
    digitalWrite(RelayPins[channel], HIGH);
    pinMode(RelayPins[channel], OUTPUT);
  }
  reportAllStates();

  storageReady_ = preferences_.begin("relaycfg", false);
  if (!storageReady_)
    Serial.println("Relay config storage unavailable; relays remain OFF.");
  else
    loadConfig();

  if (activeStorageSlot_ < 0)
    Serial.println("No valid saved relay config; relays remain OFF.");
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

bool RelayController::parseConfigJson(const uint8_t *payload, size_t length,
                                      Config (&configs)[Count], bool logErrors)
{
  if (payload == nullptr || length == 0 || length > MaxConfigPayloadBytes)
  {
    if (logErrors)
      Serial.println("Rejected relay config: invalid payload length.");
    return false;
  }

  StaticJsonDocument<768> document;
  const DeserializationError error = deserializeJson(document, payload, length);
  if (error)
  {
    if (logErrors)
      Serial.printf("Rejected relay config: invalid JSON (%s).\n", error.c_str());
    return false;
  }

  JsonArrayConst relays = document["relays"].as<JsonArrayConst>();
  if (relays.isNull() || relays.size() != Count)
  {
    if (logErrors)
      Serial.println("Rejected relay config: expected exactly four relay entries.");
    return false;
  }

  Config staged[Count] = {};
  for (size_t channel = 0; channel < Count; ++channel)
  {
    if (!parseConfig(relays[channel].as<JsonObjectConst>(), staged[channel]))
    {
      if (logErrors)
        Serial.printf("Rejected relay config: invalid settings for relay %u.\n",
                      static_cast<unsigned int>(channel + 1));
      return false;
    }
  }

  memcpy(configs, staged, sizeof(staged));
  return true;
}

bool RelayController::readConfigRecord(const char *key, uint32_t &sequence,
                                       Config (&configs)[Count])
{
  if (preferences_.getBytesLength(key) != sizeof(ConfigRecord))
    return false;

  ConfigRecord record = {};
  if (preferences_.getBytes(key, &record, sizeof(record)) != sizeof(record) ||
      record.magic != ConfigRecordMagic ||
      record.version != ConfigRecordVersion ||
      record.length == 0 || record.length > MaxConfigPayloadBytes ||
      record.checksum != checksum(
          reinterpret_cast<const uint8_t *>(&record),
          offsetof(ConfigRecord, payload) + record.length))
    return false;

  Config staged[Count] = {};
  if (!parseConfigJson(record.payload, record.length, staged, false))
    return false;

  memcpy(configs, staged, sizeof(staged));
  sequence = record.sequence;
  return true;
}

void RelayController::loadConfig()
{
  Config slotConfigs[2][Count] = {};
  uint32_t slotSequences[2] = {};
  bool valid[2] = {
      readConfigRecord("config0", slotSequences[0], slotConfigs[0]),
      readConfigRecord("config1", slotSequences[1], slotConfigs[1])};

  if (!valid[0] && !valid[1])
    return;

  const uint8_t selected = valid[0] && valid[1]
                               ? (sequenceIsNewer(slotSequences[1], slotSequences[0]) ? 1 : 0)
                               : (valid[1] ? 1 : 0);
  memcpy(configs_, slotConfigs[selected], sizeof(configs_));
  storageSequence_ = slotSequences[selected];
  activeStorageSlot_ = static_cast<int8_t>(selected);
  Serial.printf("Loaded saved relay config (sequence %lu).\n",
                static_cast<unsigned long>(storageSequence_));
  evaluateAutomation(SensorReadings());
}

bool RelayController::persistConfig(const uint8_t *payload, size_t length)
{
  if (!storageReady_ || payload == nullptr || length == 0 ||
      length > MaxConfigPayloadBytes)
    return false;

  ConfigRecord record = {};
  record.magic = ConfigRecordMagic;
  record.sequence = storageSequence_ + 1;
  record.version = ConfigRecordVersion;
  record.length = static_cast<uint16_t>(length);
  memcpy(record.payload, payload, length);
  record.checksum = checksum(
      reinterpret_cast<const uint8_t *>(&record),
      offsetof(ConfigRecord, payload) + length);

  const uint8_t nextSlot = activeStorageSlot_ == 0 ? 1 : 0;
  const char *key = nextSlot == 0 ? "config0" : "config1";
  if (preferences_.putBytes(key, &record, sizeof(record)) != sizeof(record))
  {
    Serial.println("Failed to persist relay config; previous config retained.");
    return false;
  }

  activeStorageSlot_ = static_cast<int8_t>(nextSlot);
  storageSequence_ = record.sequence;
  return true;
}

bool RelayController::applyConfigJson(const uint8_t *payload, size_t length)
{
  Config staged[Count] = {};
  if (!parseConfigJson(payload, length, staged, true))
    return false;

  if (!persistConfig(payload, length))
  {
    if (!storageReady_)
      Serial.println("Rejected relay config: non-volatile storage is unavailable.");
    return false;
  }

  for (size_t channel = 0; channel < Count; ++channel)
  {
    configs_[channel] = staged[channel];
    manualOverrides_[channel] = false;
  }

  Serial.println("Relay config validated and saved to non-volatile storage.");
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

const char *RelayController::operatingMode() const
{
  bool automaticEnabled = false;
  bool manualEnabled = false;
  for (size_t channel = 0; channel < Count; ++channel)
  {
    if (!configs_[channel].configured || !configs_[channel].enabled)
      continue;
    if (configs_[channel].automatic && !manualOverrides_[channel])
      automaticEnabled = true;
    else
      manualEnabled = true;
  }

  if (automaticEnabled && manualEnabled)
    return "MIXED";
  return automaticEnabled ? "AUTO" : "MANUAL";
}

void RelayController::reportAllStates(bool forceReport)
{
  for (size_t channel = 0; channel < Count; ++channel)
  {
    const bool outputState = digitalRead(RelayPins[channel]) == LOW;
    const bool changed = states_[channel] != outputState;
    states_[channel] = outputState;
    if (stateCallback_ != nullptr && (forceReport || changed))
      stateCallback_(channel, states_[channel]);
  }
}

void RelayController::setState(size_t channel, bool isOn, bool forceReport)
{
  if (channel >= Count)
    return;

  digitalWrite(RelayPins[channel], isOn ? LOW : HIGH);
  const bool appliedState = digitalRead(RelayPins[channel]) == LOW;
  const bool changedAfterWrite = states_[channel] != appliedState;
  states_[channel] = appliedState;
  if (stateCallback_ != nullptr)
  {
    if (changedAfterWrite || forceReport || appliedState != isOn)
      stateCallback_(channel, appliedState);
  }

  Serial.printf("Relay %u: %s%s\n", static_cast<unsigned int>(channel + 1),
                appliedState ? "ON" : "OFF",
                changedAfterWrite ? "" : " (output unchanged)");
  if (appliedState != isOn)
    Serial.printf("Relay %u requested %s but GPIO readback is %s.\n",
                  static_cast<unsigned int>(channel + 1),
                  isOn ? "ON" : "OFF",
                  appliedState ? "ON" : "OFF");
}

} // namespace agrotech
