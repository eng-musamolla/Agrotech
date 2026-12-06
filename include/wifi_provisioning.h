#pragma once

#include <Preferences.h>
#include <stddef.h>
#include <stdint.h>

namespace agrotech
{

struct WifiCredentials
{
  static const size_t MaxSsidBytes = 32;
  static const size_t MaxPasswordBytes = 63;

  uint8_t ssidLength = 0;
  uint8_t passwordLength = 0;
  char ssid[MaxSsidBytes + 1] = {};
  char password[MaxPasswordBytes + 1] = {};
};

enum class WifiProvisioningStatus : uint8_t
{
  Ready,
  Saved,
  Connecting,
  Connected,
  Error
};

enum class WifiProvisioningError : uint8_t
{
  None,
  MalformedFrame,
  UnsupportedVersion,
  TransferInProgress,
  UnknownTransfer,
  TransferIdMismatch,
  InvalidLength,
  InvalidOffset,
  IncompleteTransfer,
  InvalidCredentials,
  TransferExpired,
  Disconnected,
  QueueFull,
  ProvisioningBusy,
  StorageFailed,
  ConnectionFailed
};

struct WifiProvisioningEvent
{
  bool hasStatus = false;
  bool hasCredentials = false;
  bool transferAborted = false;
  uint16_t transferId = 0;
  WifiProvisioningStatus status = WifiProvisioningStatus::Error;
  WifiProvisioningError error = WifiProvisioningError::None;
  WifiCredentials credentials;
};

struct WifiProvisioningStatusMessage
{
  uint16_t transferId = 0;
  WifiProvisioningStatus status = WifiProvisioningStatus::Error;
  WifiProvisioningError error = WifiProvisioningError::None;
};

bool validWifiCredentials(const WifiCredentials &credentials);
const char *wifiProvisioningStatusName(WifiProvisioningStatus status);
const char *wifiProvisioningErrorCode(WifiProvisioningError error);
const char *wifiProvisioningErrorMessage(WifiProvisioningError error);

class WifiProvisioningTransfer
{
public:
  static const size_t MaxTransferBytes =
      1 + WifiCredentials::MaxSsidBytes + 1 + WifiCredentials::MaxPasswordBytes;
  static const size_t MaxChunkBytes = 14;
  static const uint32_t ExpirationMs = 30000;

  WifiProvisioningEvent processFrame(const uint8_t *frame, size_t length,
                                     uint32_t now);
  WifiProvisioningEvent expire(uint32_t now);
  WifiProvisioningEvent disconnect();
  void cancel();
  bool active() const;

private:
  WifiProvisioningEvent error(WifiProvisioningError code, uint16_t transferId,
                              bool abortTransfer);

  uint8_t credentialBytes_[MaxTransferBytes] = {};
  uint8_t totalLength_ = 0;
  uint8_t receivedLength_ = 0;
  uint16_t transferId_ = 0;
  uint32_t lastActivity_ = 0;
  bool active_ = false;
};

class WifiCredentialStore
{
public:
  bool begin();
  bool load(WifiCredentials &credentials);
  bool save(const WifiCredentials &credentials);

private:
  struct CredentialRecord
  {
    uint32_t magic;
    uint32_t sequence;
    uint8_t version;
    uint8_t ssidLength;
    uint8_t passwordLength;
    uint8_t reserved;
    char ssid[WifiCredentials::MaxSsidBytes];
    char password[WifiCredentials::MaxPasswordBytes];
    uint32_t checksum;
  };

  bool readRecord(const char *key, CredentialRecord &record);
  static bool isNewerSequence(uint32_t candidate, uint32_t current);
  static bool decodeRecord(const CredentialRecord &record,
                           WifiCredentials &credentials);

  Preferences preferences_;
  bool ready_ = false;
  int8_t activeSlot_ = -1;
  uint32_t sequence_ = 0;
};

class WifiProvisioningAttempt
{
public:
  static const uint32_t TimeoutMs = 30000;

  enum class Progress : uint8_t
  {
    None,
    CandidateConnected,
    ConnectionTimedOut
  };

  bool begin(uint16_t transferId, const WifiCredentials &candidate,
             const WifiCredentials &previous, bool hasPrevious, uint32_t now);
  Progress update(bool connected, uint32_t now);
  void reset();
  bool active() const;
  uint16_t transferId() const;
  const WifiCredentials &candidate() const;
  const WifiCredentials &previous() const;
  bool hasPrevious() const;

private:
  WifiCredentials candidate_;
  WifiCredentials previous_;
  uint16_t transferId_ = 0;
  uint32_t startedAt_ = 0;
  bool active_ = false;
  bool waitingForPersistence_ = false;
  bool hasPrevious_ = false;
};

} // namespace agrotech
