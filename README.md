# ESP32 Weather Station

Two Arduino sketches for an ESP32-based weather station. Both versions read temperature, humidity, barometric pressure, wind speed, and wind gusts; provide a local web dashboard over Wi-Fi; and show a compact summary on a small TFT display.

The two sketches use the same sensor arrangement and display hardware. The main difference is that **`weather_station_no_net.ino` calculates and displays altitude**, while **`weather_station_esp32_no_net.ino` does not**.

> **Naming note:** Despite `no_net` in the filenames, these sketches use Wi-Fi to serve a web page on the local network. They do not require an Internet connection or an external weather service.  The 'no_net' designation means I removed the SSID and password of my network from the code.

## Sketch versions

| File | Altitude | Description |
|---|---:|---|
| `weather_station_esp32_no_net.ino` | No | Standard version. Displays temperature, humidity, pressure, wind speed, and gusts. |
| `weather_station_no_net.ino` | Yes | Altitude version. Adds a pressure-derived altitude reading to the web dashboard. |

Both versions also expose sensor readings as JSON at `/data` and serve the dashboard at `/`.

## Hardware and sensor modules

The sketches are written for an **ESP32 Dev Module** and use the following modules:

- **MPL3115A2 barometric pressure / altitude sensor** — communicates over I²C. Supplies barometric pressure and the sensor's own temperature reading. In the altitude version, pressure is used to estimate altitude relative to the configured sea-level pressure.
- **AM2302 / DHT22 temperature and humidity sensor** — provides a second air-temperature reading and relative humidity.
- **DS18B20-style 1-Wire temperature probe** — provides the primary outside-temperature reading shown on the display and dashboard. The code falls back to the DHT22 temperature if the probe reading is unavailable.
- **Hall-effect anemometer** — produces pulses as the wind cups rotate. The ESP32 counts these pulses to calculate wind speed and maintains a rolling history to report the maximum gust over approximately ten minutes.
- **1.8-inch ST7735 TFT color display** — SPI display, configured for 160 × 128 pixels in landscape orientation.

### Display configuration

Both sketches are configured for a **1.8-inch ST7735 TFT (160 × 128), using the Adafruit ST7735 library**. The display is initialized with `INITR_BLACKTAB` and rotated to landscape.

The TFT is connected using the ESP32's HSPI bus. The display's `SDA` pin is SPI data (MOSI), not the I²C SDA line.

If the display has incorrect colors or shifted edges, the sketch comments suggest trying `INITR_GREENTAB` or `INITR_REDTAB` in place of `INITR_BLACKTAB`.

## Wiring reference

The pin assignments below are taken from the sketches.

| Module / signal | ESP32 GPIO | Interface |
|---|---:|---|
| MPL3115A2 SDA | 21 | I²C |
| MPL3115A2 SCL | 22 | I²C |
| DHT22 / AM2302 data | 4 | Digital |
| DS18B20-style probe data | 18 | 1-Wire |
| Anemometer Hall signal | 27 | Digital input, pull-up |
| TFT SCK / SCL | 14 | HSPI clock |
| TFT MOSI / SDA | 13 | HSPI data |
| TFT CS | 26 | HSPI chip select |
| TFT DC / A0 | 25 | Display data/command |
| TFT RST | 33 | Display reset |

The 1-Wire probe uses GPIO 18, so the TFT is assigned to the separate HSPI bus. The display does not use MISO.

**Wiring notes:**
- Connect the MPL3115A2 to the ESP32 I²C pins shown above.
- Connect the DHT22 data output to GPIO 4.
- Connect the DS18B20-style probe data line to GPIO 18. Use the pull-up arrangement required by your probe/module.
- Connect the Hall-effect anemometer output to GPIO 27. The input is configured with `INPUT_PULLUP`.
- Check the pin labels and voltage requirements for your specific breakout boards before connecting power. Do not assume every module accepts 5 V logic.

## Libraries

Install these libraries through the Arduino IDE Library Manager:

- Adafruit MPL3115A2
- Adafruit Unified Sensor
- DHT sensor library (Adafruit)
- OneWire
- DallasTemperature
- Adafruit GFX Library
- Adafruit ST7735 and ST7789 Library

The ESP32 Arduino core supplies the Wi-Fi, web server, mDNS, I²C, and SPI functionality used by the sketches.

## Configuration

Before uploading, edit the Wi-Fi settings near the top of the sketch:

```cpp
const char* WIFI_SSID = "your-wifi-name";
const char* WIFI_PASS = "your-wifi-password";
const char* HOSTNAME  = "weather";
```

The station joins the configured Wi-Fi network and starts a small web server on port 80. When mDNS is available, the dashboard can be opened at:

```text
http://weather.local
```

You can also use the IP address printed to the Serial Monitor during startup.

The sketches use a serial speed of **115200 baud** for startup messages and sensor diagnostics.

### Wind calibration

The anemometer settings are near the top of each sketch:

```cpp
const float PULSES_PER_REV = 2.0;
const float ARM_RADIUS_M   = 0.08;
const float WIND_CAL       = 1.0;
```

- `PULSES_PER_REV` is the number of Hall pulses generated per full rotation. The supplied value assumes two magnets and two pulses per revolution.
- `ARM_RADIUS_M` is the distance from the anemometer axle center to the center of a wind cup, in meters. Measure your own assembly and update this value if necessary.
- `WIND_CAL` is a calibration adjustment factor. It can be tuned against a trusted wind-speed reference.

Wind speed is updated about every three seconds. Gust is the maximum recorded wind-speed sample in a rolling buffer of 200 samples, or approximately ten minutes.

### Altitude version: sea-level pressure

Only `weather_station_no_net.ino` includes altitude calculation. It uses:

```cpp
const float SEA_LEVEL_HPA = 1013.25;
```

For a more useful altitude estimate, set this to the current local sea-level pressure in hectopascals (hPa). The result is a barometric estimate derived from pressure; it is not a GPS measurement. Changes in weather pressure can affect the displayed altitude.

## Readings and display

The small TFT provides a quick local summary. The browser dashboard provides a larger view of the readings.

The DS18B20-style probe is preferred for the main temperature value. If it is unavailable, the DHT22 temperature is used as a fallback. The DHT22 temperature and MPL3115A2 chip temperature are also available as separate readings on the web dashboard.

The dashboard refreshes its readings approximately every three seconds. It displays values in familiar units:
- Temperature: °F
- Relative humidity: %
- Pressure: inHg
- Wind speed and gust: mph
- Altitude (altitude version only): feet

The JSON endpoint is:

```text
http://weather.local/data
```

Replace `weather.local` with the ESP32's IP address if mDNS is unavailable.

## Uploading and running

1. Open the desired `.ino` file in the Arduino IDE.
2. Select **ESP32 Dev Module** (or the matching board profile for your ESP32).
3. Install the required libraries.
4. Enter your Wi-Fi SSID and password.
5. Confirm that the wiring matches the pin table.
6. Upload the sketch.
7. Open the Serial Monitor at **115200 baud** to check startup messages and sensor detection.
8. Open `http://weather.local` or the IP address printed in the Serial Monitor.

If the MPL3115A2 is not detected, the sketch reports that in the Serial Monitor. If no 1-Wire probe is detected, check the probe wiring and data-line pull-up.

## How the code works

- The Hall-effect interrupt counts anemometer pulses and applies a short debounce interval.
- Wind speed is calculated from the pulse count, elapsed time, pulses per revolution, arm radius, and calibration factor.
- Sensor readings from the DHT22, 1-Wire probe, and MPL3115A2 are refreshed on a slower interval (about ten seconds).
- The TFT is refreshed about every two seconds.
- The ESP32 web server handles browser requests and returns the dashboard page or JSON sensor data.
- If Wi-Fi disconnects, the sketch periodically attempts to reconnect.

## Notes

- These sketches are LAN-based: a phone, tablet, or computer must be on the same local network to open the dashboard.
- No cloud service, Internet weather API, or external weather data source is used.
- The altitude value is available only in `weather_station_no_net.ino`.
- Wind readings depend on the physical anemometer dimensions and calibration settings. The default values may need adjustment for your hardware.
