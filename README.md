# ESP32 Cryptocurrency & Multi-Currency Portfolio Tracker

A standalone cryptocurrency and fiat currency tracker, 15-day trend plotter, and portfolio manager built for an **ESP32-WROOM-32** and a **240x240 circular GC9A01 TFT display**.

The device operates independently without hardcoded credentials: it includes an on-screen Wi-Fi scanner and virtual keyboard to save multiple networks in Non-Volatile Storage (NVS), persistent portfolio holdings, custom currency support, and 5-button D-pad navigation.

---

## ✨ Key Features

- **Live Market Prices & 15-Day Charts:**
  - **Cryptocurrencies:** Bitcoin (`BTC`), Ethereum (`ETH`), TRON (`TRX`), Dogecoin (`DOGE`), and Nano (`XNO`) priced in **USD** (with hold-to-peek **MXN** conversion) via the **CoinGecko API**, plus 15-day historical price charts with percentage change.
  - **Fiat Currencies:** US Dollar (`USD`) and Euro (`EUR`) exchange rates and 15-day historical charts against **MXN** via the **Frankfurter API**.
  - **Auto-Refresh:** Automatically updates market data and charts every **15 minutes** and syncs time via **NTP**.
- **Portfolio Management & Custom Currencies:**
  - Track holdings per asset with custom decimal precision (up to 8 decimals for crypto) stored persistently in ESP32 **NVS (`Preferences`)**.
  - Edit holdings directly on the device using a 3x4 on-screen numeric keypad.
  - Add up to **3 custom extra currencies** (supporting 28 ISO fiat codes via Frankfurter or CoinGecko crypto IDs) and view consolidated **Holdings**, **Prices (USD/MXN)**, and **Total Portfolio Value** in the summary list view.
- **On-Device Wi-Fi Manager:**
  - Scan available networks, view saved networks, delete saved credentials, and enter passwords using a two-page on-screen virtual keyboard (alphanumeric + symbols, with Shift and Caps Lock).
- **Custom Graphics:** Includes 64x64 pixel-art currency icons (`*_icon.h`) and anti-aliased/color-coded UI tailored for a round 240x240 screen.

---

## 🛠️ Hardware & Pinout

### Components
- **Microcontroller:** ESP32-WROOM-32 (ESP32 Dev Module)
- **Display:** 1.28" Round TFT LCD Display, 240x240 resolution, **GC9A01** driver (SPI)
- **Controls:** 5 tactile push buttons (`INPUT_PULLUP`, active `LOW`)

### Display Wiring (`TFT_eSPI` `User_Setup.h`)

| Display Pin | ESP32 GPIO | Function |
| :--- | :--- | :--- |
| `MOSI` (SDA) | `GPIO 23` | SPI Data |
| `SCLK` (SCL) | `GPIO 18` | SPI Clock |
| `CS` | `GPIO 5` | Chip Select |
| `DC` | `GPIO 21` | Data / Command |
| `RST` | `GPIO 22` | Reset |

### Push Buttons Pinout (Left to Right)

| Button | ESP32 GPIO | Action |
| :--- | :--- | :--- |
| **B1 (Left)** | `GPIO 27` | Previous currency / Navigate left / Cancel |
| **B2 (Up)** | `GPIO 26` | Cycle view mode (`Price` ↔ `Chart` ↔ `Holdings`) / Navigate up |
| **B3 (Select)** | `GPIO 32` | Confirm / Cycle list views / Long press to peek MXN or edit amount |
| **B4 (Down)** | `GPIO 25` | Cycle view mode / Navigate down |
| **B5 (Right)** | `GPIO 33` | Next currency / Navigate right |

---

## 📦 Software & Dependencies

- **IDE:** Arduino IDE (v2.x)
- **Board Support:** `esp32` by Espressif Systems
- **External Libraries:**
  - [`TFT_eSPI`](https://github.com/Bodmer/TFT_eSPI) by Bodmer
  - [`ArduinoJson`](https://arduinojson.org/) by Benoit Blanchon
- **Built-in ESP32 Libraries:** `WiFi`, `WiFiClientSecure`, `HTTPClient`, `Preferences`, `SPI`, `time`

---

## 🚀 Setup & Installation

1. Install the **ESP32** board package in Arduino IDE.
2. Install **`TFT_eSPI`** and **`ArduinoJson`** from the Library Manager.
3. Configure `TFT_eSPI` (`User_Setup_Select.h` / `User_Setup.h`) with `GC9A01_DRIVER`, `240x240` resolution, and the SPI pins listed above.
4. Clone or download this repository and open `monitor_precios.ino` (keeping all `*.h` files in the same sketch folder).
5. Select **ESP32 Dev Module** and upload the sketch.
6. On first boot, navigate right to the **Config (gear icon)** screen to scan and connect to your Wi-Fi network.
