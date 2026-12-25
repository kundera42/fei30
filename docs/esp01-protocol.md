# ESP-01 ↔ STM32 Serial Protocol

Serial protocol between the ESP-01 WiFi/NTP firmware (`esp01/src/main.cpp`, v3.0) and the STM32. Taken
from the former `ESP01_STM32_INTEGRATION_GUIDE.md` and checked against the firmware source on 2026-12-25.

| | |
|---|---|
| Link | ESP-01 TX → PB7 (USART1_RX), ESP-01 RX ← PB6 (USART1_TX) |
| Format | 115200 baud, 8N1 |
| JSON framing | One object per line, terminated by `\n` |
| Time source | `pool.ntp.org`, UTC, re-synced every hour |

**What the STM32 firmware uses today:** `{"type":"time",...}` lines in JSON mode, and the `$` lines of §5. It
ignores everything else. Binary packets are not parsed.

## 1. Transmission modes

| Mode | `set_mode` value | Sends |
|---|---|---|
| JSON (default) | `"json"` | `{"type":"time",...}` line every sync interval |
| Binary | `"binary"` | 20-byte binary packet every sync interval |
| Both | `"both"` | JSON line followed by the binary packet |

The mode and interval are stored in the ESP-01's EEPROM and survive reboots. The default interval is 10 s.
Time messages are only sent once NTP has synced.

## 2. Messages from the ESP-01

| Message | Example |
|---|---|
| Boot | `{"status":"boot","version":"3.0","tx_mode":"json","sync_interval":10}` |
| WiFi connected | `{"status":"connected","ssid":"<ssid>","ip":"192.168.x.x","rssi":-69}` |
| WiFi failed | `{"status":"connect_failed","ssid":"<ssid>"}` |
| WiFi lost | `{"status":"disconnected"}` |
| Login saved on the setup page | `{"status":"credentials_saved"}`, then reboots |
| Setup network opened | `{"status":"ap_mode","ssid":"FEI30-xxxxxx","pass":"<password>","ip":"192.168.4.1"}` |
| NTP synced | `{"status":"ntp_synced","server":"pool.ntp.org"}` |
| Time | `{"type":"time","epoch":1791040206,"utc":"2026-10-03T15:10:06","year":2026,"month":10,"day":3,"hour":15,"minute":10,"second":6,"offset":120}` |

`offset` is the number of minutes from UTC to local time; all other time fields are UTC. The binary packet has
no offset.

### Binary time packet

```c
#pragma pack(push, 1)
struct BinaryTimePacket {          // 20 bytes, little-endian
  uint32_t sync_marker;            // 0xAA55AA55
  uint32_t epoch_seconds;          // Unix time, UTC
  uint32_t microseconds;           // micros() % 1000000, see note
  uint16_t year;                   // e.g. 2026
  uint8_t  month;                  // 1-12
  uint8_t  day;                    // 1-31
  uint8_t  hour;                   // 0-23
  uint8_t  minute;                 // 0-59
  uint8_t  second;                 // 0-59
  uint8_t  checksum;               // 8-bit sum of the preceding 19 bytes
};
#pragma pack(pop)
```

Note: `microseconds` is the ESP's free-running `micros()` counter modulo one second. It is **not aligned
to the start of the UTC second**, so it gives no sub-second time.

## 3. Commands to the ESP-01

Each command is one JSON line.

| Command | Response | Persists |
|---|---|---|
| `{"cmd":"get_time"}` | A time message | – |
| `{"cmd":"get_status"}` | `{"wifi_connected":true,"ap_mode":false,"time_synced":true,"ip":"...","rssi":-69}` | – |
| `{"cmd":"get_config"}` | `{"tx_mode":0,"tx_mode_name":"json","sync_interval":10,"tz":"CET-1CEST,M3.5.0,M10.5.0/3"}` | – |
| `{"cmd":"set_mode","mode":"json\|binary\|both"}` | `{"status":"mode_updated","mode":"binary"}` | EEPROM |
| `{"cmd":"set_interval","interval":60}` | `{"status":"interval_updated","interval":60}`, range 1–3600 s | EEPROM |
| `{"cmd":"set_wifi","ssid":"...","pass":"..."}` | `{"status":"credentials_saved","action":"rebooting"}`, then reboots | EEPROM |
| `{"cmd":"set_tz","tz":"CET-1CEST,M3.5.0,M10.5.0/3"}` | `{"status":"tz_updated","tz":"..."}`, POSIX format | EEPROM |
| `{"cmd":"restart"}` | `{"status":"restarting"}` | – |

## 4. Errors

| Error | Cause |
|---|---|
| `{"error":"invalid_json","message":"..."}` | Line was not valid JSON |
| `{"error":"missing_cmd"}` | No `cmd` field |
| `{"error":"unknown_command","cmd":"..."}` | Unknown `cmd` |
| `{"error":"invalid_mode"}` / `{"error":"missing_mode"}` | Bad or missing `mode` in `set_mode` |
| `{"error":"invalid_interval"}` | `interval` outside 1–3600 |
| `{"error":"invalid_tz"}` | Time zone missing or not in POSIX format |
| `{"error":"invalid_ssid_or_pass"}` | Name longer than 32, or password not 8 to 63 characters (or empty) |
| `{"error":"missing_ssid_or_pass"}` | `set_wifi` without both fields |

## 5. Web app messages

Lines of the form `$<payload>*HH`. `HH` is the XOR of all payload characters in hexadecimal. A line with a wrong
checksum is dropped. The code is in `shared/link.c`, which both chips use.

From the ESP-01 to the STM32:

| Payload | Meaning |
|---|---|
| `D0`, `D1` | Display off, on |
| `V<scene>` | 0 clock, 1 digital clock, 2 radar demo, 3 temperature and pressure, 4 own text, 5 planes |
| `R<nm>` | Radius of the outer ring, 2–250 nautical miles |
| `L<minutes>` | Sleep timer, 5–720 minutes |
| `T<text>` | Own text; a vertical bar starts a new line |
| `A<k>,<n>,<distance>,<bearing>,<track>,<altitude>,<speed>,<callsign>,<type>,<airline>` | Plane k of n, nearest first. Distance in 0.1 NM, track 999 = unknown, feet, knots. The list changes when the last plane is in. |
| `A0,0` / `AX` | No planes in range / no answer from the receiver |
| `W` | Send pictures of the tube for the next 5 seconds |
| `UB<size>,<crc32>` | Start an update: erase the space for it |
| `UD<offset>,<base64>` | Up to 128 bytes of the new program |
| `UE` | All sent: check it, restart and install |

From the STM32 to the ESP-01:

| Payload | Meaning |
|---|---|
| `S<state>,<fault>,<scene>,<range>,<minutes left>,<temp 0.1 °C>,<Pa>,<uptime s>,<loader>,<power board>,<version>,<reset reason>` | Every second. State: 0 off, 1 starting, 2 on, 3 fault. Temperature is empty without a sensor. |
| `F<base64>` | Picture of the tube, twice a second while watched: code, x, y per character |
| `UR<offset>` | Ready for the data at this offset |
| `UI` | The program is complete and will be installed |
| `UX<reason>` | The update was refused |

The settings are kept in the ESP-01. It sends them again when the STM32 has restarted or reports other values.

## 6. Web interface

All pages need HTTP Digest login. Requests that change something also need the header `X-FEI30: 1`.

| Request | Use |
|---|---|
| `GET /app` | The web app (`web/index.html`, compressed into the firmware) |
| `GET /api/state` | Everything the app shows, as JSON |
| `POST /api/set` | `on`, `scene`, `range`, `sleep`, `text`, `receiver`, `password` |
| `POST /update?chip=stm\|esp&size=<bytes>&crc=<crc32>` | New firmware as form data |

## 7. Testing by hand

Flash the USART bridge (`cmake --build build --target flash-esp-bridge`), open COM3 at 115200 and type
commands. Restore the application with `cmake --build build --target flash`. See `esp01-flashing.md`.
