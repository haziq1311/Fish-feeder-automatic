# 🐟 Automated Fish Feeding System

An ESP32-based smart fish feeder with weight-based dispensing, scheduled feeding, MQTT integration, and Telegram remote control — designed for multi-pond aquaculture operations.

---

## 📌 Project Description

This project is an automated fish feeding system built for aquaculture pond management. The system uses a load cell (HX711) to precisely measure and dispense the correct amount of feed by weight. Operators can control and monitor the feeder remotely via Telegram bot commands or MQTT messages from a central dashboard.

The feeder supports up to 5 programmable feeding schedules with NTP time synchronization, ensuring fish are fed at the right time every day — without manual intervention. All configuration, calibration data, and schedules are saved to EEPROM (Preferences) so settings persist across reboots.

Deployed in a real aquaculture environment for multi-pond fish farm operations.

---

## 🎯 Problem Solved

Traditional fish feeding is:
- **Manual** — staff must be physically present at the pond
- **Inconsistent** — feed amounts vary between staff and sessions
- **Unscheduled** — difficult to maintain precise feeding times
- **Unmonitored** — no record of how much was actually dispensed

This system automates the entire process with **precise weight-based dispensing**, **scheduled automation**, and **real-time remote monitoring**.

---

## ✨ Key Features

- ⚖️ **Weight-based feeding** — precise dispensing using HX711 load cell
- ⏰ **Up to 5 programmable schedules** — NTP-synchronized auto feeding
- 📱 **Telegram bot control** — start, stop, monitor and configure remotely
- 📡 **MQTT integration** — connect to central dashboard or automation system
- 💾 **EEPROM persistence** — settings and schedules saved across power cycles
- 🔧 **Live calibration** — calibrate load cell via Serial or Telegram
- ⏱️ **30-second feeding timeout** — safety cutoff to prevent overfeeding
- 🔄 **Auto WiFi & MQTT reconnect** — reliable operation in unstable networks

---

## 🛠️ Hardware Components

| Component | Description |
|---|---|
| ESP32 Development Board | Main microcontroller |
| HX711 Load Cell Amplifier | Weight measurement module |
| Load Cell (weight sensor) | Measures feed dispensed |
| Relay Module | Controls feeder motor (GPIO 27) |
| Vibration Sensor | Detects feeder motor activity (GPIO 33) |
| Power Supply | 12V DC |
| Feed Hopper & Rail System | Mechanical feed distribution across ponds |

---

## 🔌 Pin Configuration

| Function | GPIO Pin |
|---|---|
| HX711 Data (DT) | GPIO 21 |
| HX711 Clock (SCK) | GPIO 22 |
| Feeder Relay Control | GPIO 27 |
| Vibration Sensor | GPIO 33 |

---

## 💻 Software & Libraries

| Library | Purpose |
|---|---|
| HX711 | Load cell weight reading |
| WiFi | ESP32 WiFi connection |
| WiFiClientSecure | Secure Telegram HTTPS connection |
| UniversalTelegramBot | Telegram bot control |
| PubSubClient | MQTT messaging |
| ArduinoJson | JSON serialization |
| Preferences | EEPROM config & schedule storage |
| time.h | NTP time synchronization |

---

## ⚙️ System Architecture

```
┌─────────────────────────────────────────────────┐
│               CONTROL LAYER                     │
│                                                 │
│   Telegram Bot          MQTT Broker             │
│   (Remote Control)      (Dashboard/Automation)  │
└──────────────┬─────────────────┬────────────────┘
               │                 │
               ▼                 ▼
┌─────────────────────────────────────────────────┐
│              ESP32 CONTROLLER                   │
│                                                 │
│  • Schedule checker (NTP sync)                  │
│  • Weight monitor (HX711)                       │
│  • EEPROM config & schedule storage             │
│  • Feeding timeout safety                       │
│  • WiFi / MQTT auto-reconnect                   │
└──────────────┬──────────────────────────────────┘
               │
       ┌───────┴────────┐
       ▼                ▼
  ┌─────────┐     ┌───────────┐
  │  Relay  │     │  HX711    │
  │ (Motor) │     │ Load Cell │
  └─────────┘     └───────────┘
```

---

## 📱 Telegram Bot Commands

| Command | Description |
|---|---|
| `/start` | Show command menu |
| `/feed` | Start feeding immediately |
| `/stop` | Emergency stop |
| `/status` | Show current weight, target, feeder & MQTT status |
| `/set_target [weight]` | Set target feed weight in grams |
| `/schedules` | List all feeding schedules |
| `/add_schedule [hh:mm weight]` | Add a new schedule |
| `/delete_schedule [id]` | Delete a schedule by ID |
| `/save_weight` | Save current weight to memory |
| `/reset_target` | Reset target weight to 200g |

---

## 📡 MQTT Topics

| Topic | Direction | Description |
|---|---|---|
| `KMS/DEVICE/FEEDER/{ID}/CMD` | Subscribe | `"1"` = start, `"0"` = stop |
| `KMS/DEVICE/FEEDER/{ID}/FEED` | Subscribe | JSON with `palletWeight` and `pondSerialNumber` |
| `KMS/STATUS/FEEDER` | Publish | Status updates (weight, target, state) |

### Status JSON Published:
```json
{
  "device": "YOUR_FEEDER_ID",
  "pond": "YOUR_POND_ID",
  "current_weight": 850.5,
  "target_weight": 200.0,
  "status": "idle",
  "action": "feeding_started"
}
```

---

## ⏱️ Scheduling

- Up to **5 independent schedules** stored in EEPROM
- Each schedule has: **time (hh:mm)**, **target weight (g)**, **enabled/disabled**
- Schedules are checked every **60 seconds** using NTP-synced time (UTC+8)
- Telegram notification sent automatically when scheduled feeding triggers

---

## 🚀 Getting Started

### 1. Install Libraries
In Arduino IDE Library Manager, install:
```
HX711 by Bogdan Necula
UniversalTelegramBot
PubSubClient
ArduinoJson
```

### 2. Configure Settings
At the top of `fishfeeder.ino`, update:
```cpp
const String FEEDER_SERIAL = "YOUR_FEEDER_ID";
const String POND_SERIAL   = "YOUR_POND_ID";

const char* ssid           = "YOUR_WIFI_SSID";
const char* password       = "YOUR_WIFI_PASSWORD";

#define BOTtoken  "YOUR_TELEGRAM_BOT_TOKEN"
#define CHAT_ID   "YOUR_TELEGRAM_CHAT_ID"

const char* mqtt_server    = "YOUR_MQTT_SERVER";
```

### 3. Upload
1. Open `fishfeeder.ino` in Arduino IDE
2. Select board: **ESP32 Dev Module**
3. Select correct COM port
4. Click **Upload**

### 4. Calibrate Load Cell
After uploading, open Serial Monitor (115200 baud):
1. Type `c` → Enter calibration mode
2. Type `t` → Tare the scale (remove all weight)
3. Place a known weight (e.g. 100g)
4. Enter the weight value → calibration factor saved to EEPROM

---

## 🔧 Serial Commands

| Command | Description |
|---|---|
| `t` | Tare scale (zero reset) |
| `c` | Start calibration |
| `x` | Cancel calibration |
| `s` | List all schedules |
| `a` | Add new schedule |
| `d#` | Delete schedule by index (e.g. `d0`) |
| `w` | Save current weight to EEPROM |
| `r` | Reset target weight to 200g |

---

## 📸 Deployment

Deployed for automated multi-pond fish feeding operations at a live aquaculture site. The system runs continuously, feeding fish on schedule and reporting status to a central MQTT dashboard — reducing manual feeding labour and ensuring consistent feed amounts across all ponds.

---

## 👤 Developer

**Muhammad Haziq Bin Md Hanapi**
Electronic Engineer — Embedded Systems & IoT
📧 mhaziq1311@gmail.com

---

## 📄 License

This project is for portfolio and demonstration purposes.
