# Relay configuration MQTT protocol

The device subscribes to this retained server configuration topic:

```text
agrotech/{deviceId}/config
```

The payload must be JSON with exactly four relay entries, in channel order. The
device accepts the whole configuration or rejects it; partial updates are not
supported.

Example:

```json
{
  "relays": [
    {
      "enabled": true,
      "mode": "auto",
      "sensor": "ds18b20_1_c",
      "on_above": 30,
      "off_below": 28
    },
    {
      "enabled": true,
      "mode": "manual",
      "state": "OFF"
    },
    {
      "enabled": false,
      "mode": "manual",
      "state": "OFF"
    },
    {
      "enabled": true,
      "mode": "auto",
      "sensor": "humidity_pct",
      "on_above": 80,
      "off_below": 70
    }
  ]
}
```

Supported auto sensor names are `dht_temp_c`, `humidity_pct`,
`ds18b20_1_c`, `ds18b20_2_c`, and `mq137_voltage_v`. In auto mode, the relay turns ON at or above
`on_above`, turns OFF at or below `off_below`, and retains its current state
between those thresholds. `on_above` must be greater than `off_below`.
Unavailable sensor readings cause the configured automatic relay to turn OFF.

`enabled: false` forces that relay OFF and rejects manual ON/OFF commands for
it. Manual mode requires `state` to be `ON` or `OFF`. The existing command
topics remain:

```text
agrotech/{deviceId}/relay/{channel}/set
agrotech/{deviceId}/relay/{channel}/state
```

Commands carry `ON` or `OFF` and must not be retained. In auto mode, a manual
command temporarily overrides automation until a new config is received or
the device reboots. Publish a new retained config to clear that override.
Relay states are retained and published by the device after GPIO output
readback. The board republishes all four output states every 20 seconds while
MQTT is connected so consumers can detect stale reports. Device online status
is refreshed every 30 seconds while MQTT is connected.

Relay output pins are GPIO 14, 27, 26, and 25 for channels 1 through 4,
respectively. Outputs are active LOW: LOW is board-reported ON and HIGH is
board-reported OFF. This mapping must match the installed relay board wiring.

The backend should subscribe to
`agrotech/{deviceId}/relay/+/state` and forward each reported state to the app
over its live-update channel (WebSocket, SSE, or equivalent). Display this
board-reported GPIO output, not the requested command or configured state.
The existing state payload is only `ON` or `OFF`; the backend timestamps
receipt and discards older reports that complete out of order. MQTT retained
replays are marked stale until a live board report arrives. Reports older than
60 seconds, missing reports, and reports from offline devices are not presented
as current. The existing command and state payloads have no command ID or
board sequence number. Without relay-contact feedback wiring, GPIO readback
does not prove that the physical relay contacts or connected load actually
switched.

The device publishes `accepted` or `rejected` to
`agrotech/{deviceId}/config/ack` after processing configuration. `accepted`
means the complete config passed firmware validation, was committed to ESP32
non-volatile storage, and was applied to the local relay controller;
`rejected` means validation or persistence failed and the previous saved
configuration remains active, or safe OFF defaults remain active when no
saved config exists. A successful MQTT publish is not confirmation that the
board saved the config. The acknowledgement has no configuration ID, so
clients must not attribute an ACK to a specific publish or report the latest
config as saved based only on an uncorrelated ACK.

## Cellular SMS test

The test recipient is configured in the ignored
`include/device_config.local.h` file with `AGROTECH_SMS_TEST_NUMBER`. A test
can be requested either by publishing the non-retained payload `SEND` to
`agrotech/{deviceId}/sms/test` or by entering `SMS_TEST` followed by Enter in
the USB serial console. The modem sends one test message after registering on
the cellular network; it may temporarily start GPRS even while Wi-Fi is
available. The device publishes `requested`, then `sent` or `failed` to
`agrotech/{deviceId}/sms/status` when MQTT is connected. Serial logs report
the modem's progress and send result.

The firmware stores two checksummed configuration records in the ESP32 NVS
partition and loads the newest valid record at boot. An interrupted or invalid
record falls back to the previous valid record. If neither record is valid,
all relays remain OFF until a valid config is saved. Automatic relay behavior
continues to use local sensor readings without Wi-Fi, backend, or MQTT; new
remote commands still require connectivity. Update MQTT ACLs so the device can
subscribe to its config topic and publish its config acknowledgement; the
server must publish the retained config and subscribe to the acknowledgement,
status, relay-state, and telemetry topics.
  
## Local Bluetooth LE

The device also advertises as `Agrotech-ESP32`. The BLE pairing passkey is
generated at boot and printed to Serial Monitor at 9600 baud; it is also shown
on the display's Bluetooth page. Pair the phone with the device before reading
or writing the encrypted GATT characteristics.

The BLE stack has been changed to NimBLE to reduce RAM use alongside MQTT/TLS.
Previously bonded phones may need to forget the device and pair again; the GATT
service and characteristic UUIDs remain unchanged.

Service UUID: `89e4a001-6f7a-4b2f-9f31-8a4c320a1000`

| Characteristic UUID | Access | Value format |
| --- | --- | --- |
| `89e4a002-6f7a-4b2f-9f31-8a4c320a1000` | Encrypted write | Relay command: `1:ON`, `1:OFF` through `4:OFF` |
| `89e4a003-6f7a-4b2f-9f31-8a4c320a1000` | Encrypted read/notify | Relay states in channel order, e.g. `OFF,ON,OFF,OFF` |
| `89e4a004-6f7a-4b2f-9f31-8a4c320a1000` | Encrypted read/notify | DHT22 temperature and humidity, e.g. `29.8,81.7` |
| `89e4a005-6f7a-4b2f-9f31-8a4c320a1000` | Encrypted read/notify | DS18B20 sensor 1 temperature, e.g. `28.1` |
| `89e4a006-6f7a-4b2f-9f31-8a4c320a1000` | Encrypted read/notify | DS18B20 sensor 2 temperature, e.g. `28.3` |
| `89e4a007-6f7a-4b2f-9f31-8a4c320a1000` | Encrypted read/notify | Connectivity, e.g. `WIFI=0,GPRS=1,MQTT=1` |
| `89e4a008-6f7a-4b2f-9f31-8a4c320a1000` | Authenticated encrypted write | Versioned Wi-Fi provisioning frames |
| `89e4a009-6f7a-4b2f-9f31-8a4c320a1000` | Encrypted read/notify | Provisioning status JSON |
| `89e4a00a-6f7a-4b2f-9f31-8a4c320a1000` | Encrypted read/notify | Local JSON telemetry |
| `89e4a00b-6f7a-4b2f-9f31-8a4c320a1000` | Encrypted read/notify | Local JSON operating mode and relay outputs |

Unavailable sensor values are `null`. Manual BLE commands obey the same
server-synced relay `enabled` setting and temporary auto-mode override behavior
as MQTT commands. A mobile app should subscribe to state and telemetry
notifications and use the relay-state characteristic as the reported output.

### Wi-Fi provisioning frames on a008

The client must pair using the displayed passkey. The GATT write is rejected
unless the connection is encrypted and authenticated. A transfer is limited
to one BLE client, and an unfinished transfer expires 30 seconds after its
last valid frame. Credential strings must be valid UTF-8 without embedded NUL
bytes; lengths are byte counts.

The credential payload is:

```text
[ssidLength][ssid UTF-8 bytes][passwordLength][password UTF-8 bytes]
```

SSID length is 1–32 bytes. Password length is 0–63 bytes (zero supports open
networks). The complete payload must match those lengths exactly.

Each frame starts with protocol version `1`:

| Frame | Bytes |
| --- | --- |
| Start | `[1, 1, transferIdHi, transferIdLo, totalLength]` |
| Data | `[1, 2, transferIdHi, transferIdLo, offset, chunkLength, data...]` |
| Commit | `[1, 3, transferIdHi, transferIdLo]` |

Data chunks must be 1–14 bytes, arrive in order, and use the next expected
byte offset in the complete credential payload. The board rejects malformed,
oversized, out-of-order, mismatched, incomplete, and expired transfers with
an error status. Disconnecting before commit discards the partial credentials.

Characteristic a009 sends JSON such as
`{"transferId":4660,"status":"ready"}`. A valid start reports `ready`; a
commit reports `connecting`. After the board joins the Wi-Fi network and
durably commits the credentials to alternating, checksummed ESP32 NVS slots,
it reports `saved`, then `connected`. These statuses describe Wi-Fi, not
internet or MQTT availability. If connection or NVS persistence fails, the
board reports `error` with a stable `code` and explanatory `message`, and
reuses the previous saved or build-time credentials. Credentials are never
logged or sent over MQTT. The existing MQTT configuration and TLS behavior are
unchanged. The alternating NVS records are checksummed for integrity; this
firmware does not enable ESP-IDF NVS/flash encryption, so deployments that
require credential confidentiality against physical flash extraction must
enable the platform's NVS encryption/flash-encryption provisioning.

### Changing Wi-Fi credentials from a phone

The firmware already supports changing the Wi-Fi network without USB or an
OTA release. Use a BLE GATT client such as nRF Connect for Mobile:

1. Open the device's Bluetooth page or Serial Monitor at 9600 baud and note
   the current six-digit pairing passkey.
2. Pair with `Agrotech-ESP32` using that passkey, then connect to service
   `89e4a001-6f7a-4b2f-9f31-8a4c320a1000`.
3. Subscribe to notifications on characteristic `89e4a009-6f7a-4b2f-9f31-8a4c320a1000`.
4. Write raw hexadecimal bytes, in order, to characteristic
   `89e4a008-6f7a-4b2f-9f31-8a4c320a1000`. Use the Start, Data, and Commit
   frames below, replacing the example SSID/password with the new network.
5. Wait for `saved` and `connected` on the status characteristic. If the
   connection attempt fails, the previously saved credentials remain active.

For example only, SSID `farm` and password `password` encode as:

```text
Start:  01 01 12 34 0E
Data:   01 02 12 34 00 0E 04 66 61 72 6D 08 70 61 73 73 77 6F 72 64
Commit: 01 03 12 34
```

`12 34` is an arbitrary transfer ID for this example. Do not use this sample
network or password for a real deployment. The transfer frames contain the
credentials, so only write them to the authenticated, encrypted characteristic
after pairing with the physical device.

There is no dedicated Wi-Fi setup screen in the companion PWA; a BLE GATT
client is required for this procedure.

## SIM800L cellular fallback

The firmware uses the ESP32 Arduino PPPoS interface for SIM800L GPRS. MQTT
and OTA continue to use the ESP32's certificate-verifying TLS clients; the
firmware does not use the SIM800L's variable, modem-specific SSL mode.

Cellular fallback is disabled until a carrier APN is configured. Add the
carrier's APN to the ignored `include/device_config.local.h` file:

```cpp
#define AGROTECH_SIM800L_APN "your-carrier-apn"
```

This initial configuration supports an APN without separate APN username or
password. If the carrier requires those, do not add them as arbitrary AT
commands; confirm the carrier's PPP authentication requirements first.

The default UART2 pins are ESP32 GPIO 17 TX to modem RX and GPIO 16 RX from
modem TX. The DHT22 data line uses GPIO 32 to free GPIO 16 for UART2. Do not
use GPIO 1/TXD0 or GPIO 3/RXD0 for the modem; they are shared with USB serial.
The modem and ESP32 must share ground. Power the SIM800L from a separate supply
that matches the exact breakout board and can supply 2 A current bursts; do
not power it from the ESP32 3.3 V output. Use appropriate UART level shifting
for the module's logic voltage. Some SIM800L boards require a PWRKEY press at
power-up; this firmware does not control PWRKEY. Disable the SIM PIN before
use.

The SIM card, modem variant, antenna, carrier, and location must support 2G
GSM/GPRS. SIM800L does not support LTE, and GPRS availability depends on the
carrier's current network. Wi-Fi is preferred whenever its RSSI is at least
-75 dBm. If Wi-Fi is disconnected, cellular registration starts immediately;
if Wi-Fi is connected but weaker than -75 dBm, the firmware waits 60 seconds
before starting cellular fallback. It uses GPRS only after PPP obtains an IP
address. When Wi-Fi becomes strong again, traffic switches back to Wi-Fi and
the modem is stopped after Wi-Fi stays strong for 60 seconds. A strong Wi-Fi
link is not replaced just because MQTT is unreachable. MQTT/TLS reconnects on
each path change, so a short interruption is expected; this is automatic
failover, not a seamless handoff.

Before a cellular-enabled release, add the same APN definition to the
`DEVICE_CONFIG_LOCAL_H` GitHub Actions secret. Build and verify the release
with the modem physically connected before relying on GPRS or attempting OTA
over 2G. Large firmware downloads can be slow; maintain a stable modem power
supply and allow enough time for the signed HTTPS transfer.

### Local monitoring JSON

Characteristic a00a reports exactly `z1`, `z2`, `z3`, `hum`, and `nh3` as
finite numbers or `null`. Firmware maps `z1` and `z2` to the two DS18B20
readings, `z3` to DHT22 temperature, `hum` to DHT22 humidity, and `nh3` to
the MQ137 analog output voltage. An MQ137 on GPIO 34 uses a 30-second warm-up
and reports `null` until warm-up completes. The output voltage is not a ppm
concentration until the module has its Rs/R0 response curve calibrated.
MQ137 voltage values are notified when they
change and at least every 15 seconds while an authenticated BLE client is
connected.

Characteristic a00b reports the current local operating mode and relay
outputs, for example
`{"mode":"MIXED","fan1":false,"fan2":true,"cooler":false,"alarm":false}`.
The output keys map relay channels 1–4 to the PWA names `fan1`, `fan2`,
`cooler`, and `alarm`. `mode` is `AUTO`, `MANUAL`, or `MIXED` because this
firmware permits each relay to have an independent mode. The value is updated
on changes and at least every 15 seconds while connected. The firmware has no
PWA temperature or ammonia setpoints, so this local status does not fabricate
`t_set` or `nh3_set`.

The existing PWA source in the companion application repository currently has
no Web Bluetooth client. The additions here preserve a002–a007 and use the
PWA telemetry field names on a00a; a00b is a new local-monitoring payload and
does not alter the existing MQTT/API state contract. BLE peers should negotiate
an ATT MTU sufficient for JSON notifications; the firmware advertises a
preferred MTU of 185. The chunk format stays within the default 20-byte ATT
write payload.

MQTT telemetry includes `mq137_voltage_v` as the MQ-137 analog output voltage
and `nh3_ppm` as a separate nullable ammonia concentration. `nh3_ppm` remains
`null` until the sensor has been calibrated; the firmware does not infer ppm
from voltage alone. The legacy `nh3` field continues to mirror the raw voltage
for compatibility and must not be interpreted as ppm.

## MQTT TLS requirements

The device connects to `mqtt.amargps.com` on port `8883` using the ISRG Root X1
trust anchor in `device_config.h`. Keep the hostname in the MQTT configuration:
the ESP32 TLS client uses it for server-name indication and certificate
hostname verification. After Wi-Fi connects, the firmware synchronizes its
clock using NTP and waits for a valid system time before attempting TLS; the
clock is required to validate the certificate's validity period.

## Validation

Native provisioning protocol, NVS, and connection-attempt tests can be run
with:

```sh
g++ -std=c++11 -Wall -Wextra -I test/native/fakes -I include \
  test/native/test_wifi_provisioning.cpp src/wifi_provisioning.cpp \
  -o /tmp/agrotech-wifi-provisioning-test
/tmp/agrotech-wifi-provisioning-test
```

The relay persistence regression test is
`test/native/test_relay_controller.cpp` and can be run with:

```sh
g++ -std=c++11 -Wall -Wextra -I test/native/fakes -I include \
  -I .pio/libdeps/esp32doit-devkit-v1/ArduinoJson/src \
  test/native/test_relay_controller.cpp src/relay_controller.cpp \
  -o /tmp/agrotech-relay-controller-test
/tmp/agrotech-relay-controller-test
```

Build the ESP32 target with `pio run -e esp32doit-devkit-v1`. These host tests
and the firmware build do not verify BLE behavior or Wi-Fi reconnection on a
physical board.

For this implementation, the Wi-Fi provisioning and relay-controller native
tests passed, and the ESP32 PlatformIO build succeeded. No physical-board test
has been performed.
