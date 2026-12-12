#pragma once

#include <stdint.h>

namespace agrotech
{

enum class NetworkPath : uint8_t
{
  Offline,
  Wifi,
  Cellular
};

class CellularManager
{
public:
  void begin();
  NetworkPath update(bool wifiConnected, bool allowCellular);
  bool connected() const;
  const char *statusName() const;
  bool requestSmsTest(const char *number);
  bool takeSmsTestResult(bool &sent);

private:
  bool startModem();
  void serviceModem(unsigned long now);
  void serviceSmsTest(unsigned long now);
  bool selectPath(NetworkPath path);
  void stopModem();
  void powerOnModem();
  void powerOffModem();

  NetworkPath path_ = NetworkPath::Offline;
  unsigned long lastModemAttempt_ = 0;
  unsigned long lastAttachCheck_ = 0;
  unsigned long lastRegistrationDiagnostics_ = 0;
  unsigned long wifiWeakSince_ = 0;
  unsigned long wifiStrongSince_ = 0;
  unsigned long modemLostIpAt_ = 0;
  unsigned long smsTestStartedAt_ = 0;
  char smsTestNumber_[24] = {};
  bool configured_ = false;
  bool modemStarted_ = false;
  bool modemInDataMode_ = false;
  bool wifiAvailableForStatus_ = false;
  bool smsTestPending_ = false;
  bool smsTestResultReady_ = false;
  bool smsTestResultSent_ = false;
};

} // namespace agrotech
