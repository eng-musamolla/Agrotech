#include "wifi_provisioning.h"

#include <stddef.h>
#include <string.h>

namespace agrotech
{
namespace
{

const uint32_t CredentialMagic = 0x57494649;
const uint8_t CredentialVersion = 1;

bool validUtf8(const uint8_t *bytes, size_t length)
{
  size_t index = 0;
  while (index < length)
  {
    const uint8_t first = bytes[index++];
    if (first == 0)
      return false;
    if (first <= 0x7f)
      continue;

    if (first >= 0xc2 && first <= 0xdf)
    {
      if (index >= length || bytes[index] < 0x80 || bytes[index] > 0xbf)
        return false;
      ++index;
      continue;
    }

    if (first >= 0xe0 && first <= 0xef)
    {
      if (index + 1 >= length)
        return false;
      const uint8_t second = bytes[index];
      const uint8_t third = bytes[index + 1];
      const bool validSecond =
          (first == 0xe0 && second >= 0xa0 && second <= 0xbf) ||
          ((first >= 0xe1 && first <= 0xec) &&
           second >= 0x80 && second <= 0xbf) ||
          (first == 0xed && second >= 0x80 && second <= 0x9f) ||
          ((first >= 0xee && first <= 0xef) &&
           second >= 0x80 && second <= 0xbf);
      if (!validSecond || third < 0x80 || third > 0xbf)
        return false;
      index += 2;
      continue;
    }

    if (first >= 0xf0 && first <= 0xf4)
    {
      if (index + 2 >= length)
        return false;
      const uint8_t second = bytes[index];
      const bool validSecond =
          (first == 0xf0 && second >= 0x90 && second <= 0xbf) ||
          (first >= 0xf1 && first <= 0xf3 &&
           second >= 0x80 && second <= 0xbf) ||
          (first == 0xf4 && second >= 0x80 && second <= 0x8f);
      if (!validSecond || bytes[index + 1] < 0x80 ||
          bytes[index + 1] > 0xbf || bytes[index + 2] < 0x80 ||
          bytes[index + 2] > 0xbf)
        return false;
      index += 3;
      continue;
    }

    return false;
  }
  return true;
}

uint32_t crc32(const uint8_t *bytes, size_t length)
{
  uint32_t crc = 0xffffffff;
  for (size_t index = 0; index < length; ++index)
  {
    crc ^= bytes[index];
    for (uint8_t bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320 : 0);
  }
  return ~crc;
}

bool sameCredentials(const WifiCredentials &left,
                     const WifiCredentials &right)
{
  return left.ssidLength == right.ssidLength &&
         left.passwordLength == right.passwordLength &&
         memcmp(left.ssid, right.ssid, left.ssidLength) == 0 &&
         memcmp(left.password, right.password, left.passwordLength) == 0;
}

} // namespace

bool validWifiCredentials(const WifiCredentials &credentials)
{
  if (credentials.ssidLength == 0 ||
      credentials.ssidLength > WifiCredentials::MaxSsidBytes ||
      credentials.passwordLength > WifiCredentials::MaxPasswordBytes ||
      credentials.ssid[credentials.ssidLength] != '\0' ||
      credentials.password[credentials.passwordLength] != '\0')
    return false;

  return validUtf8(reinterpret_cast<const uint8_t *>(credentials.ssid),
                   credentials.ssidLength) &&
         validUtf8(reinterpret_cast<const uint8_t *>(credentials.password),
                   credentials.passwordLength);
}

const char *wifiProvisioningStatusName(WifiProvisioningStatus status)
{
  switch (status)
  {
  case WifiProvisioningStatus::Ready:
    return "ready";
  case WifiProvisioningStatus::Saved:
    return "saved";
  case WifiProvisioningStatus::Connecting:
    return "connecting";
  case WifiProvisioningStatus::Connected:
    return "connected";
  case WifiProvisioningStatus::Error:
  default:
    return "error";
  }
}

const char *wifiProvisioningErrorCode(WifiProvisioningError error)
{
  switch (error)
  {
  case WifiProvisioningError::MalformedFrame:
    return "malformed_frame";
  case WifiProvisioningError::UnsupportedVersion:
    return "unsupported_version";
  case WifiProvisioningError::TransferInProgress:
    return "transfer_in_progress";
  case WifiProvisioningError::UnknownTransfer:
    return "unknown_transfer";
  case WifiProvisioningError::TransferIdMismatch:
    return "transfer_id_mismatch";
  case WifiProvisioningError::InvalidLength:
    return "invalid_length";
  case WifiProvisioningError::InvalidOffset:
    return "invalid_offset";
  case WifiProvisioningError::IncompleteTransfer:
    return "incomplete_transfer";
  case WifiProvisioningError::InvalidCredentials:
    return "invalid_credentials";
  case WifiProvisioningError::TransferExpired:
    return "transfer_expired";
  case WifiProvisioningError::Disconnected:
    return "disconnected";
  case WifiProvisioningError::QueueFull:
    return "queue_full";
  case WifiProvisioningError::ProvisioningBusy:
    return "provisioning_busy";
  case WifiProvisioningError::StorageFailed:
    return "storage_failed";
  case WifiProvisioningError::ConnectionFailed:
    return "connection_failed";
  case WifiProvisioningError::None:
  default:
    return "none";
  }
}

const char *wifiProvisioningErrorMessage(WifiProvisioningError error)
{
  switch (error)
  {
  case WifiProvisioningError::MalformedFrame:
    return "The provisioning frame is malformed.";
  case WifiProvisioningError::UnsupportedVersion:
    return "The provisioning protocol version is unsupported.";
  case WifiProvisioningError::TransferInProgress:
    return "Another Wi-Fi transfer is already active.";
  case WifiProvisioningError::UnknownTransfer:
    return "No active transfer matches this frame.";
  case WifiProvisioningError::TransferIdMismatch:
    return "The frame transfer ID does not match the active transfer.";
  case WifiProvisioningError::InvalidLength:
    return "A frame or credential length is invalid.";
  case WifiProvisioningError::InvalidOffset:
    return "Data chunks must arrive in order without gaps or overlap.";
  case WifiProvisioningError::IncompleteTransfer:
    return "The credential transfer is incomplete.";
  case WifiProvisioningError::InvalidCredentials:
    return "SSID or password encoding/length is invalid.";
  case WifiProvisioningError::TransferExpired:
    return "The Wi-Fi transfer expired before it was committed.";
  case WifiProvisioningError::Disconnected:
    return "The BLE client disconnected before the transfer completed.";
  case WifiProvisioningError::QueueFull:
    return "The device could not queue the provisioning request.";
  case WifiProvisioningError::ProvisioningBusy:
    return "A Wi-Fi provisioning attempt is already in progress.";
  case WifiProvisioningError::StorageFailed:
    return "Wi-Fi credentials could not be saved to non-volatile storage.";
  case WifiProvisioningError::ConnectionFailed:
    return "The device could not connect using the supplied Wi-Fi credentials.";
  case WifiProvisioningError::None:
  default:
    return "";
  }
}

WifiProvisioningEvent WifiProvisioningTransfer::error(
    WifiProvisioningError code, uint16_t transferId, bool abortTransfer)
{
  WifiProvisioningEvent event;
  event.hasStatus = true;
  event.transferId = transferId;
  event.status = WifiProvisioningStatus::Error;
  event.error = code;
  if (abortTransfer)
  {
    event.transferAborted = true;
    cancel();
  }
  return event;
}

WifiProvisioningEvent WifiProvisioningTransfer::processFrame(
    const uint8_t *frame, size_t length, uint32_t now)
{
  if (frame == nullptr || length < 2)
    return error(WifiProvisioningError::MalformedFrame, transferId_, false);

  if (frame[0] != 1)
  {
    const uint16_t id = length >= 4
                            ? static_cast<uint16_t>((frame[2] << 8) | frame[3])
                            : transferId_;
    return error(WifiProvisioningError::UnsupportedVersion, id, false);
  }

  const uint8_t type = frame[1];
  if (type == 1)
  {
    const uint16_t id = length >= 4
                            ? static_cast<uint16_t>((frame[2] << 8) | frame[3])
                            : 0;
    if (length != 5)
      return error(WifiProvisioningError::MalformedFrame, id, false);
    if (active_)
      return error(WifiProvisioningError::TransferInProgress, id, false);

    const uint8_t totalLength = frame[4];
    if (totalLength < 3 || totalLength > MaxTransferBytes)
      return error(WifiProvisioningError::InvalidLength, id, false);

    memset(credentialBytes_, 0, sizeof(credentialBytes_));
    transferId_ = id;
    totalLength_ = totalLength;
    receivedLength_ = 0;
    lastActivity_ = now;
    active_ = true;

    WifiProvisioningEvent event;
    event.hasStatus = true;
    event.transferId = id;
    event.status = WifiProvisioningStatus::Ready;
    return event;
  }

  if (length < 4)
    return error(WifiProvisioningError::MalformedFrame, transferId_, false);

  const uint16_t id = static_cast<uint16_t>((frame[2] << 8) | frame[3]);
  if (type == 2)
  {
    if (length < 6)
      return error(WifiProvisioningError::MalformedFrame, id, id == transferId_);

    const uint8_t offset = frame[4];
    const uint8_t chunkLength = frame[5];
    if (chunkLength == 0 || chunkLength > MaxChunkBytes ||
        length != static_cast<size_t>(6 + chunkLength))
      return error(WifiProvisioningError::InvalidLength, id, id == transferId_);
    if (!active_)
      return error(WifiProvisioningError::UnknownTransfer, id, false);
    if (id != transferId_)
      return error(WifiProvisioningError::TransferIdMismatch, id, false);
    if (offset != receivedLength_)
      return error(WifiProvisioningError::InvalidOffset, id, true);
    if (static_cast<size_t>(offset) + chunkLength > totalLength_)
      return error(WifiProvisioningError::InvalidLength, id, true);

    memcpy(credentialBytes_ + offset, frame + 6, chunkLength);
    receivedLength_ = static_cast<uint8_t>(receivedLength_ + chunkLength);
    lastActivity_ = now;
    return WifiProvisioningEvent();
  }

  if (type == 3)
  {
    if (length != 4)
      return error(WifiProvisioningError::InvalidLength, id, id == transferId_);
    if (!active_)
      return error(WifiProvisioningError::UnknownTransfer, id, false);
    if (id != transferId_)
      return error(WifiProvisioningError::TransferIdMismatch, id, false);
    if (receivedLength_ != totalLength_)
      return error(WifiProvisioningError::IncompleteTransfer, id, true);

    const uint8_t ssidLength = credentialBytes_[0];
    if (ssidLength == 0 || ssidLength > WifiCredentials::MaxSsidBytes ||
        static_cast<size_t>(ssidLength) + 2 > totalLength_)
      return error(WifiProvisioningError::InvalidCredentials, id, true);

    const size_t passwordLengthOffset = static_cast<size_t>(ssidLength) + 1;
    const uint8_t passwordLength = credentialBytes_[passwordLengthOffset];
    const size_t expectedLength = passwordLengthOffset + 1 + passwordLength;
    if (passwordLength > WifiCredentials::MaxPasswordBytes ||
        expectedLength != totalLength_)
      return error(WifiProvisioningError::InvalidCredentials, id, true);

    WifiProvisioningEvent event;
    event.transferId = id;
    event.hasCredentials = true;
    event.credentials.ssidLength = ssidLength;
    event.credentials.passwordLength = passwordLength;
    memcpy(event.credentials.ssid, credentialBytes_ + 1, ssidLength);
    memcpy(event.credentials.password,
           credentialBytes_ + passwordLengthOffset + 1, passwordLength);
    event.credentials.ssid[ssidLength] = '\0';
    event.credentials.password[passwordLength] = '\0';
    if (!validWifiCredentials(event.credentials))
      return error(WifiProvisioningError::InvalidCredentials, id, true);
    cancel();
    return event;
  }

  return error(WifiProvisioningError::MalformedFrame, id, false);
}

WifiProvisioningEvent WifiProvisioningTransfer::expire(uint32_t now)
{
  if (!active_ || static_cast<uint32_t>(now - lastActivity_) < ExpirationMs)
    return WifiProvisioningEvent();
  return error(WifiProvisioningError::TransferExpired, transferId_, true);
}

WifiProvisioningEvent WifiProvisioningTransfer::disconnect()
{
  if (!active_)
    return WifiProvisioningEvent();
  return error(WifiProvisioningError::Disconnected, transferId_, true);
}

void WifiProvisioningTransfer::cancel()
{
  memset(credentialBytes_, 0, sizeof(credentialBytes_));
  totalLength_ = 0;
  receivedLength_ = 0;
  transferId_ = 0;
  lastActivity_ = 0;
  active_ = false;
}

bool WifiProvisioningTransfer::active() const
{
  return active_;
}

bool WifiCredentialStore::begin()
{
  ready_ = preferences_.begin("wificred", false);
  return ready_;
}

bool WifiCredentialStore::readRecord(const char *key,
                                     CredentialRecord &record)
{
  if (!ready_ ||
      preferences_.getBytesLength(key) != sizeof(CredentialRecord) ||
      preferences_.getBytes(key, &record, sizeof(record)) != sizeof(record))
    return false;

  return record.magic == CredentialMagic &&
         record.version == CredentialVersion &&
         record.checksum == crc32(reinterpret_cast<const uint8_t *>(&record),
                                  offsetof(CredentialRecord, checksum));
}

bool WifiCredentialStore::decodeRecord(const CredentialRecord &record,
                                       WifiCredentials &credentials)
{
  if (record.ssidLength == 0 ||
      record.ssidLength > WifiCredentials::MaxSsidBytes ||
      record.passwordLength > WifiCredentials::MaxPasswordBytes)
    return false;

  credentials = WifiCredentials();
  credentials.ssidLength = record.ssidLength;
  credentials.passwordLength = record.passwordLength;
  memcpy(credentials.ssid, record.ssid, record.ssidLength);
  memcpy(credentials.password, record.password, record.passwordLength);
  credentials.ssid[record.ssidLength] = '\0';
  credentials.password[record.passwordLength] = '\0';
  return validWifiCredentials(credentials);
}

bool WifiCredentialStore::isNewerSequence(uint32_t candidate,
                                           uint32_t current)
{
  return static_cast<int32_t>(candidate - current) > 0;
}

bool WifiCredentialStore::load(WifiCredentials &credentials)
{
  CredentialRecord records[2] = {};
  WifiCredentials decoded[2];
  const bool valid[2] = {
      readRecord("cred0", records[0]) &&
          decodeRecord(records[0], decoded[0]),
      readRecord("cred1", records[1]) &&
          decodeRecord(records[1], decoded[1])};
  if (!valid[0] && !valid[1])
  {
    activeSlot_ = -1;
    sequence_ = 0;
    return false;
  }

  const int8_t selected =
      valid[0] && valid[1]
          ? (isNewerSequence(records[1].sequence, records[0].sequence) ? 1 : 0)
          : (valid[1] ? 1 : 0);
  activeSlot_ = selected;
  sequence_ = records[selected].sequence;
  credentials = decoded[selected];
  return true;
}

bool WifiCredentialStore::save(const WifiCredentials &credentials)
{
  if (!ready_ || !validWifiCredentials(credentials))
    return false;

  WifiCredentials previous;
  load(previous);
  const int8_t targetSlot = activeSlot_ == 0 ? 1 : 0;
  CredentialRecord record = {};
  record.magic = CredentialMagic;
  record.sequence = sequence_ + 1;
  record.version = CredentialVersion;
  record.ssidLength = credentials.ssidLength;
  record.passwordLength = credentials.passwordLength;
  memcpy(record.ssid, credentials.ssid, credentials.ssidLength);
  memcpy(record.password, credentials.password, credentials.passwordLength);
  record.checksum = crc32(reinterpret_cast<const uint8_t *>(&record),
                          offsetof(CredentialRecord, checksum));

  const char *key = targetSlot == 0 ? "cred0" : "cred1";
  if (preferences_.putBytes(key, &record, sizeof(record)) != sizeof(record))
    return false;

  CredentialRecord saved = {};
  WifiCredentials verified;
  if (!readRecord(key, saved) || !decodeRecord(saved, verified) ||
      !sameCredentials(credentials, verified))
    return false;

  activeSlot_ = targetSlot;
  sequence_ = record.sequence;
  return true;
}

bool WifiProvisioningAttempt::begin(uint16_t transferId,
                                    const WifiCredentials &candidate,
                                    const WifiCredentials &previous,
                                    bool hasPrevious, uint32_t now)
{
  if (active_ || !validWifiCredentials(candidate))
    return false;

  candidate_ = candidate;
  previous_ = previous;
  hasPrevious_ = hasPrevious && validWifiCredentials(previous);
  transferId_ = transferId;
  startedAt_ = now;
  waitingForPersistence_ = false;
  active_ = true;
  return true;
}

WifiProvisioningAttempt::Progress WifiProvisioningAttempt::update(
    bool connected, uint32_t now)
{
  if (!active_ || waitingForPersistence_)
    return Progress::None;

  if (connected)
  {
    waitingForPersistence_ = true;
    return Progress::CandidateConnected;
  }

  if (static_cast<uint32_t>(now - startedAt_) >= TimeoutMs)
  {
    waitingForPersistence_ = true;
    return Progress::ConnectionTimedOut;
  }

  return Progress::None;
}

void WifiProvisioningAttempt::reset()
{
  memset(&candidate_, 0, sizeof(candidate_));
  memset(&previous_, 0, sizeof(previous_));
  transferId_ = 0;
  startedAt_ = 0;
  active_ = false;
  waitingForPersistence_ = false;
  hasPrevious_ = false;
}

bool WifiProvisioningAttempt::active() const
{
  return active_;
}

uint16_t WifiProvisioningAttempt::transferId() const
{
  return transferId_;
}

const WifiCredentials &WifiProvisioningAttempt::candidate() const
{
  return candidate_;
}

const WifiCredentials &WifiProvisioningAttempt::previous() const
{
  return previous_;
}

bool WifiProvisioningAttempt::hasPrevious() const
{
  return hasPrevious_;
}

} // namespace agrotech
