#include "cellular_manager.h"

#include "device_config.h"

#include <Arduino.h>
#include <Network.h>
#include <PPP.h>
#include <WiFi.h>
#include <stdio.h>
#include <string.h>

namespace agrotech
{
namespace
{

const unsigned long ModemRetryIntervalMs = 30000;
const unsigned long NetworkAttachPollIntervalMs = 10000;
const unsigned long WeakWifiFallbackDelayMs = 60000;
const unsigned long WifiStableIntervalMs = 60000;
const unsigned long PppReconnectDelayMs = 180000;
const unsigned long SmsTestTimeoutMs = 180000;
const unsigned long RegistrationDiagnosticsIntervalMs = 30000;
const int WeakWifiThresholdDbm = -75;

bool modemPinInUse(int pin)
{
  return pin == 2 || pin == 4 || pin == 14 || pin == 21 ||
         pin == 22 || pin == 25 || pin == 26 || pin == 27 || pin == 34;
}

bool modemPinUsable(int pin)
{
  return pin >= 0 && pin <= 33 && !(pin >= 6 && pin <= 11) &&
         pin != 0 && pin != 1 && pin != 3 && pin != 5 && pin != 12 &&
         pin != 15 && !modemPinInUse(pin);
}

bool modemPinsValid()
{
  return modemPinUsable(AGROTECH_SIM800L_TX_PIN) &&
         modemPinUsable(AGROTECH_SIM800L_RX_PIN) &&
         AGROTECH_SIM800L_TX_PIN != AGROTECH_SIM800L_RX_PIN &&
         modemPinUsable(AGROTECH_SIM800L_PWRKEY_PIN) &&
         AGROTECH_SIM800L_UART_NUM >= 1 &&
         AGROTECH_SIM800L_UART_NUM <= 2;
}

} // namespace

void CellularManager::begin()
{
  configured_ = AGROTECH_SIM800L_APN[0] != '\0';
  if (!configured_)
  {
    Serial.println("SIM800L fallback disabled; set AGROTECH_SIM800L_APN to enable it.");
    return;
  }

  if (!modemPinsValid())
  {
    Serial.println("SIM800L fallback disabled; UART/PWRKEY pins conflict with board wiring.");
    configured_ = false;
    return;
  }

  pinMode(AGROTECH_SIM800L_PWRKEY_PIN, OUTPUT);
  digitalWrite(AGROTECH_SIM800L_PWRKEY_PIN, HIGH);

  Serial.printf("SIM800L GPRS fallback configured on UART%u, TX GPIO%d, RX GPIO%d, PWRKEY GPIO%d.\n",
                static_cast<unsigned int>(AGROTECH_SIM800L_UART_NUM),
                AGROTECH_SIM800L_TX_PIN, AGROTECH_SIM800L_RX_PIN,
                AGROTECH_SIM800L_PWRKEY_PIN);
}

NetworkPath CellularManager::update(bool wifiConnected, bool allowCellular)
{
  const unsigned long now = millis();
  wifiAvailableForStatus_ = wifiConnected;
  serviceModem(now);
  if (smsTestPending_ && allowCellular && configured_ && !modemStarted_)
    startModem();
  const int wifiRssi = wifiConnected ? WiFi.RSSI() : -127;
  const bool wifiStrong = wifiConnected && wifiRssi >= WeakWifiThresholdDbm;

  if (wifiStrong)
  {
    wifiWeakSince_ = 0;
    if (wifiStrongSince_ == 0)
      wifiStrongSince_ = now == 0 ? 1 : now;

    selectPath(NetworkPath::Wifi);

    if (path_ == NetworkPath::Wifi && modemStarted_ && !smsTestPending_ &&
        now - wifiStrongSince_ >= WifiStableIntervalMs)
      stopModem();
  }
  else
  {
    wifiStrongSince_ = 0;

    if (wifiConnected)
    {
      if (wifiWeakSince_ == 0)
      {
        wifiWeakSince_ = now == 0 ? 1 : now;
        Serial.printf("Wi-Fi is weak at %d dBm; cellular fallback waits %lu seconds.\n",
                      wifiRssi,
                      WeakWifiFallbackDelayMs / 1000);
      }
      if (allowCellular && configured_ && !modemStarted_ &&
          (smsTestPending_ ||
           now - wifiWeakSince_ >= WeakWifiFallbackDelayMs))
        startModem();
    }
  }

  if (!wifiConnected)
  {
    wifiWeakSince_ = 0;
    if (path_ == NetworkPath::Wifi)
      path_ = NetworkPath::Offline;

    if (allowCellular && configured_ && !modemStarted_)
      startModem();
  }

  serviceModem(now);
  serviceSmsTest(now);
  const bool weakWifiFallbackReady =
      wifiConnected && !wifiStrong && wifiWeakSince_ != 0 &&
      now - wifiWeakSince_ >= WeakWifiFallbackDelayMs;
  if (connected() && allowCellular && !wifiStrong &&
      (!wifiConnected || weakWifiFallbackReady))
    selectPath(NetworkPath::Cellular);
  else if ((!connected() || !allowCellular) &&
           path_ == NetworkPath::Cellular)
    path_ = NetworkPath::Offline;

  return path_;
}

bool CellularManager::requestSmsTest(const char *number)
{
  if (!configured_ || number == nullptr || number[0] == '\0' ||
      strlen(number) >= sizeof(smsTestNumber_) || smsTestPending_)
    return false;

  for (const char *character = number; *character != '\0'; ++character)
  {
    if (!((*character >= '0' && *character <= '9') || *character == '+' ||
          *character == '#' || *character == '*'))
      return false;
  }

  snprintf(smsTestNumber_, sizeof(smsTestNumber_), "%s", number);
  smsTestStartedAt_ = millis();
  smsTestPending_ = true;
  smsTestResultReady_ = false;
  Serial.println("SMS test requested; waiting for SIM800L network registration.");
  return true;
}

bool CellularManager::takeSmsTestResult(bool &sent)
{
  if (!smsTestResultReady_)
    return false;

  sent = smsTestResultSent_;
  smsTestResultReady_ = false;
  return true;
}

void CellularManager::serviceSmsTest(unsigned long now)
{
  if (!smsTestPending_)
    return;

  if (now - smsTestStartedAt_ >= SmsTestTimeoutMs)
  {
    Serial.println("SMS test failed: SIM800L did not become ready within 180 seconds.");
    smsTestPending_ = false;
    smsTestResultReady_ = true;
    smsTestResultSent_ = false;
    return;
  }

  if (!modemStarted_ || !modemInDataMode_ || !PPP.attached())
    return;

  Serial.println("SIM800L registered; sending cellular SMS test.");
  smsTestResultSent_ =
      PPP.sms(smsTestNumber_, "Agrotech Farmware: cellular SMS test successful.");
  Serial.println(smsTestResultSent_ ? "SMS test sent successfully."
                                    : "SMS test failed: SIM800L rejected the message.");
  memset(smsTestNumber_, 0, sizeof(smsTestNumber_));
  smsTestPending_ = false;
  smsTestResultReady_ = true;
}

bool CellularManager::connected() const
{
  return modemStarted_ && PPP.connected() && PPP.hasIP();
}

const char *CellularManager::statusName() const
{
  if (!configured_)
    return "disabled";
  if (!modemStarted_)
    return wifiAvailableForStatus_ ? "off" : "retry";
  if (connected())
    return "ready";
  if (modemInDataMode_)
    return "IP wait";
  return "waiting";
}

bool CellularManager::startModem()
{
  const unsigned long now = millis();
  if (!configured_ ||
      (lastModemAttempt_ != 0 &&
       now - lastModemAttempt_ < ModemRetryIntervalMs))
    return false;

  lastModemAttempt_ = now == 0 ? 1 : now;
  if (!PPP.setApn(AGROTECH_SIM800L_APN) ||
      !PPP.setPins(AGROTECH_SIM800L_TX_PIN, AGROTECH_SIM800L_RX_PIN))
  {
    Serial.println("SIM800L UART/APN configuration failed.");
    return false;
  }

  PPP.sendAtBurst(true);
  Serial.println("Starting SIM800L PPP modem.");
  powerOnModem();
  if (!PPP.begin(PPP_MODEM_SIM800, AGROTECH_SIM800L_UART_NUM,
                 AGROTECH_SIM800L_BAUD))
  {
    PPP.end();
    powerOffModem();
    Serial.println("SIM800L did not respond; will retry.");
    return false;
  }

  Serial.println("SIM800L modem responded; waiting for network registration.");
  modemStarted_ = true;
  modemInDataMode_ = false;
  lastAttachCheck_ = 0;
  modemLostIpAt_ = 0;
  return true;
}

void CellularManager::serviceModem(unsigned long now)
{
  if (!modemStarted_)
    return;

  if (modemInDataMode_)
  {
    if (connected())
    {
      modemLostIpAt_ = 0;
      return;
    }

    if (modemLostIpAt_ == 0)
      modemLostIpAt_ = now == 0 ? 1 : now;
    if (now - modemLostIpAt_ >= PppReconnectDelayMs)
    {
      Serial.println("SIM800L PPP lost its IP for 3 minutes; restarting modem.");
      stopModem();
      lastModemAttempt_ = now;
    }
    return;
  }

  if (lastAttachCheck_ != 0 &&
      now - lastAttachCheck_ < NetworkAttachPollIntervalMs)
    return;

  lastAttachCheck_ = now == 0 ? 1 : now;
  if (!PPP.attached())
  {
    const int radioState = PPP.radioState();
    const int signalStrength = PPP.RSSI();
    Serial.printf("SIM800L waiting for registration (radio=%d, RSSI=%d).\n",
                  radioState, signalStrength);
    if (lastRegistrationDiagnostics_ == 0 ||
        now - lastRegistrationDiagnostics_ >=
            RegistrationDiagnosticsIntervalMs)
    {
      lastRegistrationDiagnostics_ = now == 0 ? 1 : now;
      String simStatus;
      String registrationStatus;
      const bool simStatusRead = PPP.cmd("AT+CPIN?", simStatus, 2000);
      const bool registrationStatusRead =
          PPP.cmd("AT+CREG?", registrationStatus, 2000);
      Serial.printf("SIM status%s: %s; network status%s: %s\n",
                    simStatusRead ? "" : " query failed",
                    simStatus.c_str(),
                    registrationStatusRead ? "" : " query failed",
                    registrationStatus.c_str());
    }
    return;
  }

  Serial.println("SIM800L registered; starting PPP data mode.");
  if (!PPP.mode(ESP_MODEM_MODE_CMUX))
  {
    Serial.println("SIM800L could not enter PPP data mode.");
    return;
  }
  modemInDataMode_ = true;
}

bool CellularManager::selectPath(NetworkPath path)
{
  bool selected = false;
  if (path == NetworkPath::Wifi)
    selected = Network.setDefaultInterface(WiFi.STA);
  else if (path == NetworkPath::Cellular && connected())
    selected = Network.setDefaultInterface(PPP);

  if (!selected)
  {
    Serial.printf("Could not select %s as the default network path.\n",
                  path == NetworkPath::Wifi ? "Wi-Fi" : "cellular");
    return false;
  }

  if (path_ != path)
  {
    path_ = path;
    if (path == NetworkPath::Wifi)
      Serial.println("Default network path: Wi-Fi.");
    else
      Serial.println("Default network path: SIM800L GPRS.");
  }
  return true;
}

void CellularManager::stopModem()
{
  if (!modemStarted_)
    return;

  PPP.end();
  powerOffModem();
  modemStarted_ = false;
  modemInDataMode_ = false;
  modemLostIpAt_ = 0;
  lastAttachCheck_ = 0;
  Serial.println("SIM800L PPP stopped; Wi-Fi is stable.");
}

void CellularManager::powerOnModem()
{
  Serial.printf("SIM800L PWRKEY GPIO%d: power-on pulse.\n",
                AGROTECH_SIM800L_PWRKEY_PIN);
  digitalWrite(AGROTECH_SIM800L_PWRKEY_PIN, LOW);
  delay(1500);
  digitalWrite(AGROTECH_SIM800L_PWRKEY_PIN, HIGH);
}

void CellularManager::powerOffModem()
{
  Serial.printf("SIM800L PWRKEY GPIO%d: power-off pulse.\n",
                AGROTECH_SIM800L_PWRKEY_PIN);
  digitalWrite(AGROTECH_SIM800L_PWRKEY_PIN, LOW);
  delay(1500);
  digitalWrite(AGROTECH_SIM800L_PWRKEY_PIN, HIGH);
}

} // namespace agrotech
