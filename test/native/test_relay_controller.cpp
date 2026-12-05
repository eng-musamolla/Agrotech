#include "relay_controller.h"

#include <Arduino.h>
#include <assert.h>
#include <string.h>

#include <string>
#include <map>

FakeSerial Serial;
bool Preferences::failNextWrite = false;
std::map<std::string, std::vector<uint8_t>> Preferences::values_;

namespace
{

std::map<uint8_t, int> gpioLevels;
int ignoredWritePin = 0;
bool lastReportedStates[agrotech::RelayController::Count] = {};
size_t stateReportCounts[agrotech::RelayController::Count] = {};

void resetReports()
{
  memset(stateReportCounts, 0, sizeof(stateReportCounts));
}

void captureAppliedState(size_t channel, bool isOn)
{
  lastReportedStates[channel] = isOn;
  ++stateReportCounts[channel];
}

} // namespace

void fakeDigitalWrite(uint8_t pin, int value)
{
  if (pin != ignoredWritePin)
    gpioLevels[pin] = value;
}

int fakeDigitalRead(uint8_t pin)
{
  const auto found = gpioLevels.find(pin);
  return found == gpioLevels.end() ? HIGH : found->second;
}

namespace
{

const char *ManualOnConfig =
    "{\"relays\":[{\"enabled\":true,\"mode\":\"manual\",\"state\":\"ON\"},"
    "{\"enabled\":false,\"mode\":\"manual\",\"state\":\"OFF\"},"
    "{\"enabled\":true,\"mode\":\"manual\",\"state\":\"OFF\"},"
    "{\"enabled\":true,\"mode\":\"manual\",\"state\":\"OFF\"}]}";
const char *ManualOffConfig =
    "{\"relays\":[{\"enabled\":true,\"mode\":\"manual\",\"state\":\"OFF\"},"
    "{\"enabled\":false,\"mode\":\"manual\",\"state\":\"OFF\"},"
    "{\"enabled\":true,\"mode\":\"manual\",\"state\":\"OFF\"},"
    "{\"enabled\":true,\"mode\":\"manual\",\"state\":\"OFF\"}]}";
const char *AllEnabledOffConfig =
    "{\"relays\":[{\"enabled\":true,\"mode\":\"manual\",\"state\":\"OFF\"},"
    "{\"enabled\":true,\"mode\":\"manual\",\"state\":\"OFF\"},"
    "{\"enabled\":true,\"mode\":\"manual\",\"state\":\"OFF\"},"
    "{\"enabled\":true,\"mode\":\"manual\",\"state\":\"OFF\"}]}";
const char *InvalidConfig =
    "{\"relays\":[{\"enabled\":true,\"mode\":\"auto\",\"sensor\":\"humidity_pct\","
    "\"on_above\":60,\"off_below\":60},"
    "{\"enabled\":false,\"mode\":\"manual\",\"state\":\"OFF\"},"
    "{\"enabled\":true,\"mode\":\"manual\",\"state\":\"OFF\"},"
    "{\"enabled\":true,\"mode\":\"manual\",\"state\":\"OFF\"}]}";
const char *AutomaticConfig =
    "{\"relays\":[{\"enabled\":true,\"mode\":\"auto\",\"sensor\":\"humidity_pct\","
    "\"on_above\":80,\"off_below\":70},"
    "{\"enabled\":false,\"mode\":\"manual\",\"state\":\"OFF\"},"
    "{\"enabled\":true,\"mode\":\"manual\",\"state\":\"OFF\"},"
    "{\"enabled\":true,\"mode\":\"manual\",\"state\":\"OFF\"}]}";

bool apply(agrotech::RelayController &controller, const char *config)
{
  return controller.applyConfigJson(
      reinterpret_cast<const uint8_t *>(config), strlen(config));
}

void testValidationAndRestartRestore()
{
  Preferences::clear();
  agrotech::RelayController firstBoot;
  firstBoot.begin();
  assert(!apply(firstBoot, InvalidConfig));
  assert(apply(firstBoot, ManualOnConfig));

  agrotech::RelayController afterRestart;
  afterRestart.setStateCallback(captureAppliedState);
  resetReports();
  afterRestart.begin();
  assert(afterRestart.state(0));
  assert(!afterRestart.state(1));
  assert(lastReportedStates[0]);
  assert(stateReportCounts[0] >= 2);
}

void testInvalidConfigKeepsLastValidConfig()
{
  Preferences::clear();
  agrotech::RelayController controller;
  controller.begin();
  assert(apply(controller, ManualOnConfig));
  assert(!apply(controller, InvalidConfig));

  agrotech::RelayController afterRestart;
  afterRestart.begin();
  assert(afterRestart.state(0));
}

void testSaveFailureKeepsPreviousConfigAcrossRestart()
{
  Preferences::clear();
  agrotech::RelayController controller;
  controller.begin();
  assert(apply(controller, ManualOffConfig));

  Preferences::failNextWrite = true;
  assert(!apply(controller, ManualOnConfig));
  controller.evaluateAutomation(agrotech::SensorReadings());
  assert(!controller.state(0));

  agrotech::RelayController afterRestart;
  afterRestart.begin();
  assert(!afterRestart.state(0));
}

void testAutomaticRelaysOperateLocallyAfterRestart()
{
  Preferences::clear();
  agrotech::RelayController configured;
  configured.begin();
  assert(apply(configured, AutomaticConfig));

  agrotech::RelayController offlineAfterRestart;
  offlineAfterRestart.begin();
  agrotech::SensorReadings readings;
  readings.humidity = 82;
  offlineAfterRestart.evaluateAutomation(readings);
  assert(offlineAfterRestart.state(0));

  readings.humidity = 75;
  offlineAfterRestart.evaluateAutomation(readings);
  assert(offlineAfterRestart.state(0));

  readings.humidity = 65;
  offlineAfterRestart.evaluateAutomation(readings);
  assert(!offlineAfterRestart.state(0));
}

void testSafeDefaultsWithoutValidSavedConfig()
{
  Preferences::clear();
  agrotech::RelayController controller;
  controller.begin();
  for (size_t channel = 0; channel < agrotech::RelayController::Count; ++channel)
    assert(!controller.state(channel));
}

void testManualAndAutomaticReportsReflectAppliedGpio()
{
  Preferences::clear();
  gpioLevels.clear();
  ignoredWritePin = 0;
  agrotech::RelayController controller;
  controller.setStateCallback(captureAppliedState);
  controller.begin();

  resetReports();
  ignoredWritePin = 14;
  assert(apply(controller, ManualOnConfig));
  controller.evaluateAutomation(agrotech::SensorReadings());
  assert(stateReportCounts[0] == 1);
  assert(!lastReportedStates[0]);
  assert(controller.state(0) == false);

  ignoredWritePin = 0;
  controller.evaluateAutomation(agrotech::SensorReadings());
  assert(lastReportedStates[0]);
  assert(gpioLevels[14] == LOW);

  resetReports();
  controller.applyManualCommand(0, false, "TEST");
  assert(stateReportCounts[0] == 1);
  assert(!lastReportedStates[0]);
  assert(gpioLevels[14] == HIGH);

  controller.applyManualCommand(0, true, "TEST");
  assert(stateReportCounts[0] == 2);
  assert(lastReportedStates[0]);
  assert(gpioLevels[14] == LOW);

  resetReports();
  assert(apply(controller, AutomaticConfig));
  agrotech::SensorReadings readings;
  readings.humidity = 65;
  controller.evaluateAutomation(readings);
  assert(stateReportCounts[0] == 1);
  assert(!lastReportedStates[0]);
  assert(gpioLevels[14] == HIGH);

  readings.humidity = 82;
  controller.evaluateAutomation(readings);
  assert(stateReportCounts[0] == 2);
  assert(lastReportedStates[0]);
  assert(gpioLevels[14] == LOW);

  readings.humidity = 65;
  controller.evaluateAutomation(readings);
  assert(stateReportCounts[0] == 3);
  assert(!lastReportedStates[0]);
  assert(gpioLevels[14] == HIGH);

  gpioLevels[14] = LOW;
  controller.reportAllStates();
  assert(controller.state(0));
  assert(lastReportedStates[0]);
}

void testRelayChannelPinMapping()
{
  Preferences::clear();
  gpioLevels.clear();
  agrotech::RelayController controller;
  controller.setStateCallback(captureAppliedState);
  controller.begin();
  assert(apply(controller, AllEnabledOffConfig));
  controller.evaluateAutomation(agrotech::SensorReadings());

  const uint8_t expectedPins[agrotech::RelayController::Count] = {14, 27, 26, 25};
  for (size_t channel = 0; channel < agrotech::RelayController::Count; ++channel)
  {
    resetReports();
    controller.applyManualCommand(channel, true, "TEST");
    assert(controller.state(channel));
    assert(lastReportedStates[channel]);
    assert(stateReportCounts[channel] == 1);
    assert(gpioLevels[expectedPins[channel]] == LOW);
  }
}

} // namespace

int main()
{
  testValidationAndRestartRestore();
  testInvalidConfigKeepsLastValidConfig();
  testSaveFailureKeepsPreviousConfigAcrossRestart();
  testAutomaticRelaysOperateLocallyAfterRestart();
  testSafeDefaultsWithoutValidSavedConfig();
  testManualAndAutomaticReportsReflectAppliedGpio();
  testRelayChannelPinMapping();
}
