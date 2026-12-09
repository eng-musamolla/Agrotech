#include "firmware_update.h"

#include "device_config.h"
#include "firmware_version.h"
#include "mqtt_manager.h"
#include "ota_public_key.h"

#include <Arduino.h>
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <Network.h>
#include <Update.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <esp_system.h>
#include <mbedtls/base64.h>
#include <mbedtls/md.h>
#include <mbedtls/pk.h>
#include <stdio.h>
#include <string.h>

namespace agrotech
{
namespace
{

const uint32_t MaximumFirmwareSize = 0x1E0000;
const unsigned long WifiDownloadTimeoutMs = 10000;
const unsigned long CellularDownloadTimeoutMs = 30000;
const unsigned long WifiTlsHandshakeTimeoutSeconds = 15;
const unsigned long CellularTlsHandshakeTimeoutSeconds = 60;

bool validVersion(const char *version, unsigned long (&parts)[3])
{
  char trailing;
  return version != nullptr &&
         sscanf(version, "%lu.%lu.%lu%c", &parts[0], &parts[1], &parts[2],
                &trailing) == 3;
}

bool newerVersion(const char *candidate, const char *current)
{
  unsigned long candidateParts[3];
  unsigned long currentParts[3];
  if (!validVersion(candidate, candidateParts) ||
      !validVersion(current, currentParts))
    return false;

  for (size_t index = 0; index < 3; ++index)
  {
    if (candidateParts[index] != currentParts[index])
      return candidateParts[index] > currentParts[index];
  }
  return false;
}

bool isSha256(const char *value)
{
  if (value == nullptr || strlen(value) != 64)
    return false;
  for (size_t index = 0; index < 64; ++index)
  {
    const char character = value[index];
    if (!((character >= '0' && character <= '9') ||
          (character >= 'a' && character <= 'f')))
      return false;
  }
  return true;
}

void logHttpsConnectivity()
{
  IPAddress address;
  if (Network.hostByName(MQTT_BROKER_HOST, address) != 1)
  {
    Serial.printf("HTTPS DNS lookup failed for %s.\n", MQTT_BROKER_HOST);
    return;
  }

  Serial.printf("HTTPS host resolved to %s.\n", address.toString().c_str());
  WiFiClient tcpClient;
  const bool connected = tcpClient.connect(address, 443);
  Serial.printf("HTTPS TCP port 443: %s.\n",
                connected ? "connected" : "unreachable");
  tcpClient.stop();
}

} // namespace

bool FirmwareUpdate::fail(const char *message)
{
  snprintf(error_, sizeof(error_), "%s", message);
  Serial.printf("Firmware update failed: %s\n", error_);
  return false;
}

const char *FirmwareUpdate::error() const
{
  return error_;
}

bool FirmwareUpdate::verifySignature(const char *target, const char *version,
                                     uint32_t size, const char *sha256,
                                     const char *signature)
{
  char canonical[192];
  const int canonicalLength = snprintf(
      canonical, sizeof(canonical), "agrotech-ota-v1\n%s\n%s\n%lu\n%s\n",
      target, version, static_cast<unsigned long>(size), sha256);
  if (canonicalLength <= 0 ||
      static_cast<size_t>(canonicalLength) >= sizeof(canonical))
    return false;

  unsigned char signatureBytes[MBEDTLS_PK_SIGNATURE_MAX_SIZE] = {};
  size_t signatureLength = 0;
  const int decodeResult = mbedtls_base64_decode(
      signatureBytes, sizeof(signatureBytes), &signatureLength,
      reinterpret_cast<const unsigned char *>(signature), strlen(signature));
  if (decodeResult != 0)
    return false;

  unsigned char digest[32];
  const mbedtls_md_info_t *mdInfo =
      mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
  if (mdInfo == nullptr ||
      mbedtls_md(mdInfo, reinterpret_cast<const unsigned char *>(canonical),
                 static_cast<size_t>(canonicalLength), digest) != 0)
    return false;

  mbedtls_pk_context publicKey;
  mbedtls_pk_init(&publicKey);
  const int parseResult = mbedtls_pk_parse_public_key(
      &publicKey,
      reinterpret_cast<const unsigned char *>(OTA_SIGNING_PUBLIC_KEY_PEM),
      sizeof(OTA_SIGNING_PUBLIC_KEY_PEM));
  const int verifyResult =
      parseResult == 0
          ? mbedtls_pk_verify(&publicKey, MBEDTLS_MD_SHA256, digest,
                              sizeof(digest), signatureBytes, signatureLength)
          : parseResult;
  mbedtls_pk_free(&publicKey);
  return verifyResult == 0;
}

bool FirmwareUpdate::validateManifest(const uint8_t *payload, size_t length)
{
  if (payload == nullptr || length == 0 || length >= 1024)
    return fail("invalid manifest length");

  StaticJsonDocument<1024> document;
  if (deserializeJson(document, payload, length))
    return fail("manifest is not valid JSON");

  const char *target = document["target"] | "";
  const char *version = document["version"] | "";
  const char *sha256 = document["sha256"] | "";
  const char *signature = document["signature"] | "";
  const char *url = document["url"] | "";
  const uint32_t size = document["size"] | 0;

  if (strcmp(target, AGROTECH_FIRMWARE_TARGET) != 0)
    return fail("firmware target mismatch");
  if (!newerVersion(version, AGROTECH_FIRMWARE_VERSION))
    return fail("version is invalid or not newer than installed firmware");
  if (size == 0 || size > MaximumFirmwareSize)
    return fail("firmware size is outside the OTA partition limit");
  if (!isSha256(sha256))
    return fail("manifest SHA-256 is invalid");
  if (strncmp(url, "https://", 8) != 0 || strlen(url) >= sizeof(url_))
    return fail("download URL must be a valid HTTPS URL");
  if (strlen(signature) == 0 || strlen(signature) > 160)
    return fail("manifest signature has an invalid length");
  if (!verifySignature(target, version, size, sha256, signature))
    return fail("manifest signature verification failed");
  if (MQTT_ROOT_CA[0] == '\0')
    return fail("HTTPS root CA is not configured");

  snprintf(version_, sizeof(version_), "%s", version);
  snprintf(url_, sizeof(url_), "%s", url);
  snprintf(sha256_, sizeof(sha256_), "%s", sha256);
  size_ = size;
  return true;
}

bool FirmwareUpdate::downloadAndInstall(const char *url, uint32_t size,
                                        const char *sha256,
                                        bool cellularPath)
{
  const unsigned long downloadTimeoutMs =
      cellularPath ? CellularDownloadTimeoutMs : WifiDownloadTimeoutMs;
  const unsigned long handshakeTimeoutSeconds =
      cellularPath ? CellularTlsHandshakeTimeoutSeconds
                   : WifiTlsHandshakeTimeoutSeconds;

  WiFiClientSecure secureClient;
  secureClient.setCACert(MQTT_ROOT_CA);
  secureClient.setTimeout(downloadTimeoutMs);
  secureClient.setHandshakeTimeout(handshakeTimeoutSeconds);

  HTTPClient http;
  http.setTimeout(downloadTimeoutMs);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  if (!http.begin(secureClient, url))
    return fail("could not initialize HTTPS download");

  const int responseCode = http.GET();
  if (responseCode != HTTP_CODE_OK)
  {
    if (responseCode < 0)
      logHttpsConnectivity();

    char message[sizeof(error_)] = {};
    if (responseCode < 0)
    {
      char tlsError[64] = {};
      const int tlsErrorCode = secureClient.lastError(tlsError, sizeof(tlsError));
      if (tlsErrorCode != 0)
      {
        snprintf(message, sizeof(message), "HTTPS GET %d; TLS %d: %.48s",
                 responseCode, tlsErrorCode, tlsError);
      }
      else
      {
        const String detail = HTTPClient::errorToString(responseCode);
        snprintf(message, sizeof(message), "HTTPS GET %d: %.55s",
                 responseCode, detail.c_str());
      }
    }
    else
    {
      snprintf(message, sizeof(message), "HTTPS GET returned HTTP %d",
               responseCode);
    }
    http.end();
    return fail(message);
  }
  if (http.getSize() != static_cast<int>(size))
  {
    http.end();
    return fail("download size does not match signed manifest");
  }

  if (!Update.begin(size, U_FLASH))
  {
    http.end();
    Update.printError(Serial);
    return fail("could not prepare inactive OTA partition");
  }
  if (!Update.setSHA256(sha256))
  {
    Update.abort();
    http.end();
    return fail("could not configure firmware SHA-256 verification");
  }

  Stream *stream = http.getStreamPtr();
  stream->setTimeout(downloadTimeoutMs);
  const size_t written = Update.writeStream(*stream);
  http.end();
  if (written != size)
  {
    Update.abort();
    return fail("firmware download was incomplete");
  }
  if (!Update.end())
  {
    Update.printError(Serial);
    return fail("firmware verification or OTA activation failed");
  }
  return true;
}

bool FirmwareUpdate::install(const uint8_t *payload, size_t length,
                             MqttManager &mqtt)
{
  error_[0] = '\0';
  if (!validateManifest(payload, length))
  {
    mqtt.publishFirmwareUpdateStatus("rejected");
    return false;
  }

  mqtt.publishFirmwareUpdateStatus("downloading");
  mqtt.disconnectForFirmwareUpdate();
  if (!downloadAndInstall(url_, size_, sha256_,
                          mqtt.cellularPathActive()))
  {
    mqtt.publishFirmwareUpdateStatus(error_);
    return false;
  }

  Serial.printf("Firmware %s installed; rebooting.\n", version_);
  return true;
}

} // namespace agrotech
