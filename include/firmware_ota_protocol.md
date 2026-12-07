# Firmware OTA protocol

## Release artifacts

Push a semantic version tag such as `v1.2.3` to build a firmware release.
GitHub Actions requires the repository secrets `OTA_SIGNING_PRIVATE_KEY` and
`DEVICE_CONFIG_LOCAL_H`. The latter contains the ignored
`include/device_config.local.h` contents used for the device build. Never
commit either value.

The release contains `firmware.bin` and `firmware.manifest.json`. The backend
must obtain the private release asset using server-side GitHub credentials and
make it available through a short-lived HTTPS URL. Never put GitHub credentials
in device firmware.

## MQTT contract

The device publishes update checks to
`agrotech/{deviceId}/firmware/check` with this payload:

```json
{"version":"1.2.3","target":"esp32doit-devkit-v1"}
```

The backend may request an immediate check by publishing `check` to
`agrotech/{deviceId}/firmware/notify`. The device also checks on MQTT
connection and periodically.

The backend responds, without retaining the message, on
`agrotech/{deviceId}/firmware/manifest`:

```json
{
  "version": "1.2.3",
  "target": "esp32doit-devkit-v1",
  "size": 1318730,
  "sha256": "lowercase-64-character-hex-digest",
  "signature": "base64-encoded-ECDSA-signature",
  "url": "https://short-lived-download.example/firmware.bin"
}
```

The signature covers this exact UTF-8 message, including the final newline:

```text
agrotech-ota-v1
{target}
{version}
{size}
{sha256}
```

The backend must preserve the signed fields and add only `url`. The device
validates the signature, target, version, image size, SHA-256 digest, and HTTPS
certificate before installing to the inactive OTA partition. The download
host's certificate chain must be trusted by `MQTT_ROOT_CA` in the device
configuration, and the HTTPS response must include the signed image's exact
`Content-Length`. The short-lived URL must remain valid long enough for a
device to download the whole image.

The device publishes status text to
`agrotech/{deviceId}/firmware/status`. Use MQTT ACLs to restrict update
manifests to the backend and checks/status to the device.

The device defers a received update manifest while any relay output is ON. The
backend should treat `deferred: relay active` as a reason to send a fresh
manifest later rather than relying on a short-lived URL.

The OTA code currently verifies and installs into the inactive slot, but
automatic boot-health rollback has not been enabled or tested. Do not treat
this as production-ready until rollback is configured for the bootloader and
the update/recovery flow has been tested on physical devices.
