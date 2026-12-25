# User Manual (UM)

How to wire up, power, flash and read out the fei30 controller: a NUCLEO-L432KC with an ESP-01 WiFi
time source, a BMP180 temperature/pressure sensor and the bit-banged display.
For firmware internals, see [SPM.md](SPM.md).

## 1. What the device does

- Keeps time in the STM32 real-time clock (32.768 kHz crystal) and corrects it from internet time (NTP)
  that the ESP-01 sends.
- Measures temperature and air pressure once a second with a BMP180 sensor.
- Shows a clock, planes nearby, temperature and pressure, your own text or a radar demo on the display.
- Has a web app for a phone or computer on the same network (§4.3).
- Reports time and sensor readings once a second over USB (the ST-LINK virtual COM port).

## 2. What you need

| Item | Notes |
|---|---|
| NUCLEO-L432KC | With the carrier board holding the ESP-01 |
| ESP-01 / ESP-01S | Programmed with the firmware from `esp01/` |
| HW-706 BMP180 breakout | Has its own pull-ups and regulator |
| Display | Connected to the DATA/CLOCK lines |
| USB cable | Powers the board and provides programming and the COM port |
| PC tools | STM32CubeProgrammer, Arm GNU Toolchain, CMake, Ninja (see SPM §4.1) |

## 3. Wiring

Nucleo pin names are the labels printed next to the header pins.

### 3.1 BMP180 (HW-706)

| HW-706 | Nucleo | MCU pin |
|---|---|---|
| VCC | 3V3 | – |
| GND | GND | – |
| SCL | A6 | PA7 |
| SDA | D12 | PB4 |

### 3.2 ESP-01 (on the carrier board)

| ESP-01 | Nucleo | MCU pin |
|---|---|---|
| TX | D4 | PB7 |
| RX | D5 | PB6 |
| VCC | carrier 3.3 V regulator (not the Nucleo 3V3) | – |

### 3.3 Display

| Signal | Nucleo | MCU pin |
|---|---|---|
| DATA | D0 | PA10 |
| CLOCK | D10 | PA11 |

### 3.4 Power board and front button (only with `POWER_BOARD=ON`)

| Signal | Nucleo | MCU pin | Direction |
|---|---|---|---|
| EN, display supplies on | D3 | PB0 | to power board J5 pin 1 |
| OK, +12 V and -12 V are on | D6 | PB1 | from power board J5 pin 2 |
| FAULT, red light | D2 | PA12 | to power board J5 pin 3 |
| Front button, to 0 V | D11 | PB5 | from the panel |

### 3.5 Pins you must leave free

A4 and A5 are bridged on the Nucleo to D4/D5, the ESP-01 serial lines. Don't connect anything else to
them.

## 4. Flashing the firmware

From the project folder:

```
cmake --build build --target flash
```

Afterwards the command prints one of these lines:

- `FLASH_SR.PEMPTY not set, nothing to do`: normal.
- `FLASH_SR.PEMPTY was set: cleared it and reset target`: the board would otherwise have started ST's
  built-in bootloader instead of the firmware; the script fixed that. See SPM §7.1.

To update the ESP-01 firmware, follow `docs/esp01-flashing.md`.

### 4.1 Setting up WiFi

The firmware contains no WiFi name or password. A new ESP-01 opens its own network:

1. Read the name and password of the setup network on the COM port, in the line
   `{"status":"ap_mode","ssid":"FEI30-xxxxxx","pass":"..."}`. The password is different for every module and
   stays the same after a firmware update, so put it on a label.
2. Join that network with a phone and open `http://192.168.4.1`.
3. Fill in your WiFi name, password and time zone. The box restarts and joins your network.

If your network can't be reached for 20 seconds, the setup network opens again. The box also keeps trying
your network every minute, except while a phone is connected to the setup network.

### 4.2 Switching the display (only with `POWER_BOARD=ON`)

The display is off after every start. Press the front button to switch it on or off. It switches off by
itself after 2 hours. A red light means that the supplies did not come up within 1 second, or dropped. The
box does not retry; press once to clear the fault and once more to switch on.

### 4.3 The web app

1. Once the box is on your WiFi, open `http://fei30-xxxxxx.local` (the name of the setup network, in small
   letters). If that name does not work on your phone, use the address from the `"status":"connected"` line on
   the COM port, or from the device list of your router.
2. Log in as `fei30`. The password is the one of the setup network, on the label, until you change it in the app.

The app works on your home network only and uses plain HTTP. Do not open the box to the internet in your
router. If you forget a changed password, erase the ESP-01 and set it up again (`docs/esp01-flashing.md`).

Without the power board the app can't switch the supplies: "off" then only stops the drawing.

**Planes nearby** needs your own ADS-B receiver on the same network: PiAware, dump1090-fa or readsb. Enter its
IP address under Settings. For another web path, add it, for example `192.168.1.10/tar1090`. Names that end in
`.local` do not work here. The receiver must know its own position, because range and bearing start there.

- The tube shows up to 12 planes inside the outer ring, with north at the top. A dot in front of each plane
  shows its direction of flight.
- The plane between brackets changes every 6 seconds. Its callsign, type, airline, range in nautical miles and
  bearing are below the radar.
- The airline comes from the first three letters of the callsign and a list in the firmware. The type comes
  from the database on the receiver. Either stays empty when unknown.

### 4.4 Updating over WiFi

Choose the part and the file under "Update the firmware" in the app:

| Part | File |
|---|---|
| Display processor (STM32) | `build/stm32l432-blink.bin`, built with `-DLOADER=ON` |
| WiFi processor (ESP-01) | `esp01/.pio/build/esp01_1m/firmware.bin` |

The STM32 needs the loader first: configure with `-DLOADER=ON` and run `--target flash` once over USB. If the
power fails while the loader installs an update, it starts again at the next power-up. USB flashing always
works as a way back. If an ESP-01 update does not start, program it over USB with `--target flash-esp01`.

## 5. Reading the output

Open the ST-LINK virtual COM port (COM3 on the development PC; check Device Manager under "STMicroelectronics
STLink Virtual COM Port") at **115200 baud, 8 data bits, no parity, 1 stop bit**. Any terminal works:
PuTTY, Tera Term, the VS Code serial monitor.

Once a second:

```
RTC: 2026-10-03 15:10:06
BMP180: T=30.0 C P=1031.04 hPa Alt=-147.1 m
```

After every start there is one extra line with the reason, for example `RESET: power`, `RESET: watchdog` or
`RESET: software`. With `POWER_BOARD=ON` there is also a `DISPLAY:` line (`off`, `starting`, `on`, `fault`).

Every 10 s or so the ESP-01's time message is also passed through:

```
{"type":"time","epoch":1791040206,"utc":"2026-10-03T15:10:06","year":2026,"month":10,"day":3,"hour":15,"minute":10,"second":6,"offset":120}
```

| Field | Meaning |
|---|---|
| `RTC:` | Board time in UTC. |
| `T=` | Temperature in °C, 0.1 °C resolution, measured by the sensor chip itself. |
| `P=` | Absolute air pressure in hPa (not corrected to sea level). |
| `Alt=` | Altitude estimated from pressure against the standard 1013.25 hPa. Only meaningful relative to that reference; on a high-pressure day it reads below zero. |
| `BMP180: no sensor` | The sensor did not answer. The firmware retries every second, so you can connect it while the board runs. |

The reported time is UTC. The clock hands show local time, using `offset` (minutes from UTC). They appear
once the ESP-01 has sent the time; until then only the hour markers are drawn.

## 6. Interpreting sensor readings

- **Temperature reads high:** the BMP180 measures its own temperature. Next to the Nucleo, the regulator or
  in a closed box it reads a few degrees above the room.
- **Pressure noise:** ±0.1 hPa from one reading to the next is normal.
- **Comparing with weather reports:** weather stations report pressure reduced to sea level (QNH). Your
  reading is lower by about 0.12 hPa per metre of elevation.

## 7. Troubleshooting

| Symptom | Likely cause | What to do |
|---|---|---|
| No output on the COM port after flashing | Board started ST's built-in bootloader (PEMPTY) | Unplug and replug USB, or see SPM §7.1 |
| No output at all | Wrong COM port or baud rate | Check Device Manager; use 115200 8N1 |
| `BMP180: no sensor` | Wiring, SDA/SCL swapped, or no power to the breakout | Check §3.1; SCL is A6, SDA is D12 |
| RTC shows `2025-01-01`, no clock hands | Board was just powered up and hasn't heard from the ESP-01 yet | Wait up to 10 s for the next ESP-01 time message |
| RTC never updates | ESP-01 not on WiFi, or wrong credentials | Look for the setup network (§4.1); watch for `{"type":"time"...}` lines |
| The web app says "The display processor does not answer" | The STM32 has old firmware, or its serial link is broken | Update the STM32 over USB |
| "The receiver does not answer" | Wrong address, or the receiver is off | Open `http://<address>/skyaware` on your phone |
| "The receiver does not share its position" | No location set in the receiver | Set the location in PiAware |
| Altitude strongly negative | High air pressure | Expected, see §5 |
