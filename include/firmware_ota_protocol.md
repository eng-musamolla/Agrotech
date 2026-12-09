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

## Publishing your own OTA release

The current latest release is `v0.1.2`; use the next unused semantic version
for a new release. From the repository:

1. Make and review your changes. Check `git status --short` and
   `git diff --check`; stage only the files intended for the release.
2. Commit the changes on `main`.
3. Create and push a version tag that points at that commit:

   ```sh
   git tag -a v0.1.3 -m "Release v0.1.3"
   git push origin main
   git push origin v0.1.3
   ```

   Replace `v0.1.3` with the next unused version.
4. In GitHub, open **Actions → Firmware release** and wait for the tagged
   workflow to finish successfully. It builds the ESP32 firmware, signs the
   manifest, and publishes both release assets. A failed workflow does not
   create an installable release.
5. The VPS backend uses the release assets to publish a signed manifest when
   the device checks for updates. The device checks after MQTT connects and
   every six hours. Request an immediate check by publishing `check` to
   `agrotech/{deviceId}/firmware/notify`.
6. Confirm all relay outputs are OFF before an update is attempted. Firmware
   deliberately defers an update while any relay is ON. After reboot, verify
   the reported firmware version is the tagged version.

The GitHub Actions repository secrets `DEVICE_CONFIG_LOCAL_H` and
`OTA_SIGNING_PRIVATE_KEY` must be configured. `DEVICE_CONFIG_LOCAL_H` must
match the local ignored device configuration used for the release. Never
commit, print, or paste either secret into a source file or public log. Keep a
USB recovery path available until the OTA update has been verified on the
physical board.

Wi-Fi credentials can be changed without publishing or flashing a firmware
release. See the authenticated BLE Wi-Fi provisioning instructions in
`relay_config_protocol.md`.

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
