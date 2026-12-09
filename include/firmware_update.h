#pragma once

#include <stddef.h>
#include <stdint.h>

namespace agrotech
{

class MqttManager;

class FirmwareUpdate
{
public:
  bool install(const uint8_t *payload, size_t length, MqttManager &mqtt);
  const char *error() const;

private:
  bool validateManifest(const uint8_t *payload, size_t length);
  bool verifySignature(const char *target, const char *version,
                       uint32_t size, const char *sha256,
                       const char *signature);
  bool downloadAndInstall(const char *url, uint32_t size,
                          const char *sha256, bool cellularPath);
  bool fail(const char *message);

  char version_[24] = {};
  char url_[512] = {};
  char sha256_[65] = {};
  uint32_t size_ = 0;
  char error_[96] = {};
};

} // namespace agrotech
