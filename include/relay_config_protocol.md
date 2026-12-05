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
`ds18b20_1_c`, and `ds18b20_2_c`. In auto mode, the relay turns ON at or above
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
| `89e4a007-6f7a-4b2f-9f31-8a4c320a1000` | Encrypted read/notify | Connectivity, e.g. `WIFI=1,MQTT=0` |

Unavailable sensor values are `null`. Manual BLE commands obey the same
server-synced relay `enabled` setting and temporary auto-mode override behavior
as MQTT commands. A mobile app should subscribe to state and telemetry
notifications and use the relay-state characteristic as the reported output.

## MQTT TLS requirements

The device connects to `mqtt.amargps.com` on port `8883` using the ISRG Root X1
trust anchor in `device_config.h`. Keep the hostname in the MQTT configuration:
the ESP32 TLS client uses it for server-name indication and certificate
hostname verification. After Wi-Fi connects, the firmware synchronizes its
clock using NTP and waits for a valid system time before attempting TLS; the
clock is required to validate the certificate's validity period.
