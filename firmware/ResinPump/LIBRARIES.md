# Required Arduino Libraries

Install all libraries via **Arduino IDE → Tools → Manage Libraries** or the Arduino CLI.

---

## Core Libraries (Built-in to ESP32 Arduino Core)

| Library | Notes |
|---|---|
| `Wire` | I2C bus — included with ESP32 Arduino |
| `SPI` | SPI bus — included with ESP32 Arduino |
| `Preferences` | NVS key-value storage — included with ESP32 Arduino |
| `esp_task_wdt` | Hardware watchdog — included with ESP32 Arduino |

---

## External Libraries (Install via Library Manager)

### 1. Display — Adafruit SH110X

```
Name: Adafruit SH110X
Version: ≥ 2.1.10
URL: https://github.com/adafruit/Adafruit_SH110X
```

Supports SH1106 and SH1107 OLED controllers (common on 1.3" OLEDs).

> **Using SSD1306 instead?** Replace `#include <Adafruit_SH110X.h>` and
> `Adafruit_SH1106G` with `#include <Adafruit_SSD1306.h>` and `Adafruit_SSD1306`
> in `display_ui.h`.

---

### 2. Display Graphics — Adafruit GFX

```
Name: Adafruit GFX Library
Version: ≥ 1.11.9
URL: https://github.com/adafruit/Adafruit-GFX-Library
```

Required dependency of Adafruit SH110X.

---

### 3. Touchscreen — XPT2046

```
Name: XPT2046_Touchscreen
Version: ≥ 1.4.0
Author: Paul Stoffregen
URL: https://github.com/PaulStoffregen/XPT2046_Touchscreen
```

Resistive touchscreen controller over SPI.

> **Capacitive touch (FT6236)?** Replace `XPT2046_Touchscreen` in `touch_input.h`
> with the `Adafruit_FT6206` library and adjust `begin()` / `getPoint()` calls.

---

## Arduino IDE Board Configuration

| Setting | Value |
|---|---|
| Board | "ESP32 Dev Module" |
| Upload Speed | 921600 |
| CPU Frequency | 240 MHz |
| Flash Frequency | 80 MHz |
| Flash Mode | QIO |
| Flash Size | 4 MB (32Mb) |
| Partition Scheme | Default 4MB with spiffs |
| Core Debug Level | None (or Error for debugging) |
| PSRAM | Disabled |

---

## Arduino CLI Install Commands

```bash
arduino-cli lib install "Adafruit SH110X"
arduino-cli lib install "Adafruit GFX Library"
arduino-cli lib install "XPT2046_Touchscreen"
```
