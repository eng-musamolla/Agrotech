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

private:
  bool startModem();
  void serviceModem(unsigned long now);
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
  bool configured_ = false;
  bool modemStarted_ = false;
  bool modemInDataMode_ = false;
  bool wifiAvailableForStatus_ = false;
};

} // namespace agrotech
