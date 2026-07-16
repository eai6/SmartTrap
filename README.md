# SmartTrap v2.0

**Low-Power IoT Moth Trap Counter for Fall Armyworm Monitoring**

An automated monitoring system that detects, counts, and logs moth entries into pheromone bucket traps. Designed for sustainable Fall Armyworm (FAW) management in agricultural settings.

![License](https://img.shields.io/badge/license-CC%20BY--NC--SA%204.0-blue.svg)
![Platform](https://img.shields.io/badge/platform-ESP32--S3-green.svg)
![Version](https://img.shields.io/badge/version-2.0-orange.svg)

![Alt text](smartTrap_client.png)

---

## What's new in v2.0 — BLE‑native, no button, no LCD

v2.0 removes the physical **button** and **16×2 LCD**. All interaction now happens
from a **React Native mobile app** (iOS + Android) over Bluetooth Low Energy — the
phone is the trap's "human interface":

- **BLE re‑added** using the low‑RAM **NimBLE** stack so it coexists with the
  camera (BLE was cut in v1.5 for RAM; NimBLE brings it back).
- **Live status & counts** stream to the app; a moth detection pushes an `EVENT:`
  in real time.
- **On‑demand WiFi hotspot** for fast bulk image download (BLE handles control,
  small files, and CSVs; WiFi handles the heavy JPEG bursts).
- **Set the clock from the app** (`SETTIME`) — no more re‑flashing to sync time.

See [`mobile/`](mobile/) for the app and
[`docs/SmartTrap_v2.0_BLE_Protocol.md`](docs/SmartTrap_v2.0_BLE_Protocol.md) for the
BLE/WiFi wire contract. The v1.9 firmware is preserved at
[`backup/SmartTrap_v1.9.ino`](backup/SmartTrap_v1.9.ino).

---

## Overview

SmartTrap is a low-cost IoT device that automates the monitoring of Fall Armyworm moth populations. It uses infrared beam-break detection to count moths entering pheromone traps, records image bursts of each detection, logs events to the SD card, and connects to a phone app over Bluetooth Low Energy (BLE) for status, configuration, and data download.

### Key Applications
- Fall Armyworm population monitoring
- Agricultural research and pest management
- Integrated Pest Management (IPM) decision support
- Scalable deployment across multiple field sites

---

## Features

### Core Functionality
- **4-Beam IR Detection** - Accurate moth counting with debounce + cooldown filtering
- **Image Burst Capture** - 10-frame JPEG burst to SD on each detection
- **Scheduled Daily Photo** - One reference photo per day at a configurable hour
- **Detection & Health Logging** - `detections.csv`, `daily_photos.csv`, `beam_health.csv`
- **SD Card Storage** - Local data storage with organized folder structure

### Connectivity & Data Management (v2.0)
- **BLE (NimBLE)** - Always-advertising; the mobile app's primary link for status,
  counts, config, and small-file download
- **Live Push** - Real-time `EVENT:` on each detection and `BEAM:` on beam health
- **On-Demand WiFi Hotspot** - Fast bulk image download over HTTP
- **Encrypted Pairing** - BLE bonding + 6-digit passkey
- **Set Clock from App** - `SETTIME` writes the DS3231 RTC
- **Auto Count Recovery** - Count derived from `detections.csv`; survives reboots
- **USB Mass Storage** - Wired offload fallback (started from the app)

### Power Management
- **Scheduled Sleep Mode** - Configurable active hours (default: 8 PM - 6 AM)
- **Deep Sleep** - Ultra-low power consumption during inactive periods
- **RTC Timer Wake** - Wakes on schedule (button wake removed in v2.0)
- **Battery Support** - 3.7V LiPo battery or power bank with USB charging

### Mobile App (React Native — iOS + Android)
- **Dashboard** - Live count, time, mode, component health, storage, memory
- **File Browser** - Navigate the SD card, download logs and images
- **Settings** - Clock sync, USB mode, full reset

---

## Hardware Requirements

### Main Components

| Component | Model | Purpose |
|-----------|-------|---------|
| Microcontroller | XIAO ESP32S3 Sense | Processing, camera, microphone, SD card, BLE + WiFi |
| Real-Time Clock | DS3231 | Accurate timestamps (I²C) |
| IR Emitter | 940nm LED ×4 | Beam-break transmitters (4-beam) |
| IR Receiver | 38kHz module ×4 | Beam-break receivers |
| Phone | iOS / Android | Runs the SmartTrap app — replaces button + LCD |

> **Removed in v2.0:** the 16×2 I²C LCD and the tactile button. The app is the
> interface now. (The DHT11 / DS18B20 / soil-moisture environmental sensors were
> already removed in firmware v1.6 to free GPIO for the 4-beam IR array.)


![Alt text](hardware.jpeg)

### Resistors Required (4 total)

| Value | Color Code | Purpose | Connection |
|-------|------------|---------|------------|
| 100Ω | Brown-Black-Brown | IR LED current limit (×4, one per LED) | D6/D0 → IR LED → GND |

### Pin Configuration

```
D0 (GPIO1)  → IR LED pair #2 (LEDs #3+#4) via 100Ω each, 38kHz PWM
D3 (GPIO4)  → FREE (was Button — removed in v2.0)
D4 (GPIO5)  → I2C SDA (RTC only — LCD removed in v2.0)
D5 (GPIO6)  → I2C SCL (RTC only — LCD removed in v2.0)
D6 (GPIO43) → IR LED pair #1 (LEDs #1+#2) via 100Ω each, 38kHz PWM
D7 (GPIO44) → IR Receivers ×4 (parallel, INPUT_PULLUP)
D8-D10      → RESERVED (SD Card - do not use)
```

---

## Software Requirements

### Arduino IDE Setup

1. **Install Arduino IDE 2.0+** from [arduino.cc](https://www.arduino.cc/en/software)

2. **Add ESP32 Board Package**
   - Go to `File → Preferences`
   - Add to "Additional Boards Manager URLs":
     ```
     https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json
     ```
   - Go to `Tools → Board → Boards Manager`
   - Search "esp32" and install (version 2.0.8 or higher)

3. **Select Board Settings**
   - Board: `XIAO_ESP32S3` (or `ESP32S3 Dev Module` — the hardware is a XIAO ESP32S3 Sense)
   - USB CDC On Boot: `Enabled` ⚠️ Required for Serial output
   - PSRAM: `OPI PSRAM`
   - **Partition Scheme: `Huge APP (3MB No OTA/1MB SPIFFS)`** ⚠️ Required — see below
   - Port: Select your device port

> ⚠️ **The partition scheme is not optional.** The firmware is ~1.4 MB; the default
> scheme allows 1.31 MB, so the build fails at **106%** with *"text section exceeds
> available space in board"*. `Huge APP` fits at 44%. (`Minimal SPIFFS` also works, at
> 71%.) Nothing here uses SPIFFS — all storage is the SD card — so the SPIFFS partition
> is dead weight. On the `XIAO_ESP32S3` target, choose `Maximum APP (7.9MB)`.

### Required Libraries

Install via `Sketch → Include Library → Manage Libraries`:

- `RTClib` - DS3231 real-time clock
- `NimBLE-Arduino` (by h2zero) - low-RAM BLE stack — **version matters, see below**

> 🛑 **NimBLE version vs. ESP32 core version — read this before flashing.**
>
> **NimBLE-Arduino 1.4.x crashes on init with ESP32 core ≥ 3.3.7.** The device
> boot-loops every ~3 seconds inside `NimBLEDevice::init()`, before `setup()` finishes —
> no BLE, no detection, nothing. It is not a RAM problem and not a wiring problem; NimBLE
> fixed it in **2.3.8** and 1.4.x (end-of-life) never got the fix. Verified on hardware.
>
> The firmware's BLE code is currently written against the **1.4.x** API, so pick one:
>
> | | ESP32 core | NimBLE | Code changes |
> |---|---|---|---|
> | **(a)** | **< 3.3.7** (e.g. 3.2.x) | 1.4.3 | none — works as-is |
> | **(b)** | ≥ 3.3.7 (e.g. 3.3.10) | ≥ 2.3.8 | **BLE code must be ported to the 2.x API** |
>
> Option (a) is the quickest path to a working bench unit; (b) is the maintainable one.
> The firmware has a compile-time guard that refuses the broken combination rather than
> letting you discover it as a boot loop in the field. See `docs/SmartTrap_v2.0_Audit.md`
> **F20**.

> WiFi and `WebServer` ship with the ESP32 core — no extra install. Do **not**
> also enable the classic Bluedroid BLE; NimBLE replaces it.

---

## Installation

1. **Clone the repository**
   ```bash
   git clone https://github.com/Team-Insect-Net/SmartTrap.git
   cd SmartTrap
   ```

2. **Open the firmware**
   - Open `SmartTrap_eai6.ino` in Arduino IDE

3. **Configure settings** (optional)
   ```cpp
   #define DEVICE_NAME         "SmartTrap_001"    // Unique device ID (BLE + WiFi name)
   #define BLE_PASSKEY         123456             // 6-digit BLE pairing passkey
   #define WIFI_AP_PASSWORD    "trap12345"        // WiFi hotspot password (>= 8 chars)
   #define ACTIVE_START_HOUR   20                 // Start monitoring (8 PM)
   #define ACTIVE_END_HOUR     6                  // Stop monitoring (6 AM)
   ```

4. **Upload to device**
   - Connect XIAO ESP32S3 Sense via USB-C
   - Select correct port in Arduino IDE
   - Click Upload

5. **Verify installation**
   - Open Serial Monitor (115200 baud)
   - Check all components show "OK"

---

## Usage

The trap has **no button and no screen** in v2.0 — everything is done from the
mobile app. On power-up it begins monitoring immediately and advertises over BLE.

### Mobile app (primary interface)

1. Build and install the app from [`mobile/`](mobile/) (see its README — BLE needs
   a dev/EAS build, not Expo Go).
2. Open the app → **Scan** → tap your trap (`SmartTrap_001`).
3. Pair when prompted (default passkey **`123456`**, firmware `BLE_PASSKEY`).
4. Use the tabs:
   - **Dashboard** — live count, time, mode, component health, storage, memory.
   - **Files** — browse the SD card, download CSVs/images over BLE, or raise the
     **WiFi hotspot** for fast full-resolution image download.
   - **Settings** — sync the clock, start USB drive mode, reset all data.

### Downloading images fast (WiFi)

Image bursts are large, so on the **Files** tab tap *Start WiFi image download*.
The trap raises a WiFi hotspot (`SmartTrap_001` / `trap12345`); join it and open
`http://192.168.4.1/` to pull full-resolution JPEGs, then turn the hotspot off.

### Resetting Detection Count

In the app: **Settings → Reset**. This deletes `/events` and `/logs` and sets the
count back to 0. (The count is derived from `detections.csv`.)

### Wired offload (fallback)

**Settings → Start USB drive mode**, then plug the trap into a computer to mount
the SD card as a USB drive.

### Legacy web client

The old `SmartTrap_v1.0_Client.html` Web-Bluetooth client still connects (same
UUIDs) and is handy for desktop testing, but the mobile app is the supported path.

### Data Files

```
/logs/
  ├── detections.csv     # Detection events (one row per moth)
  ├── daily_photos.csv   # Scheduled daily photo log
  └── beam_health.csv    # IR beam blocked/restored events

/events/
  └── YYYYMMDD/                        # Daily folders
      └── img_YYYYMMDD_HHMMSS_fNN.jpg  # 10-frame JPEG burst per detection

/daily/
  └── YYYYMMDD_HH.jpg    # Scheduled daily reference photo
```

---

## Data Format

### detections.csv
```csv
timestamp,detection_num,event_dir,burst_timestamp,frames,audio_file
2026-07-16 21:45:32,1,/events/20260716,20260716_214532,10,
```

---

## Power Consumption

| Mode | Current | Duration (3000mAh) |
|------|---------|-------------------|
| Active monitoring | ~100-120mA | ~25-30 hours |
| Recording | ~300mA | - |
| Deep sleep | ~14µA | ~24 years |

### Estimated Battery Life

| Battery | Estimated Runtime |
|---------|------------------|
| 3,000mAh | 7-10 days |
| 10,000mAh | 3-4 weeks |
| 20,000mAh | 6-8 weeks |

---

## Documentation

| Document | Description |
|----------|-------------|
| [BLE/WiFi Protocol (v2.0)](docs/SmartTrap_v2.0_BLE_Protocol.md) | Wire contract between firmware and app |
| [Mobile App](mobile/README.md) | React Native app setup and structure |
| [Hardware Guide](docs/SmartTrap_v1.0_Hardware_Guide.md) | Wiring diagrams, component list, assembly (v1.x) |
| [Firmware Guide](docs/SmartTrap_v1.0_Firmware_Guide.md) | Arduino setup, configuration (v1.x) |
| [Field Guide](docs/SmartTrap_v1.0_Field_Guide.md) | Deployment, maintenance, troubleshooting |
| [Quick Reference](docs/SmartTrap_v1.0_Quick_Reference.md) | Single-page printable card |

---

## Troubleshooting

| Problem | Solution |
|---------|----------|
| No Serial output | Enable "USB CDC On Boot" in Arduino IDE |
| Upload fails | Hold BOOT → Press RESET → Release → Upload |
| SD card not detected | Use FAT32 format, ≤32GB card |
| Trap not in app scan list | Check power; confirm BLE is on; pull to rescan |
| Pairing fails | Enter passkey `123456` (firmware `BLE_PASSKEY`) |
| Compile error: `NimBLEDevice.h not found` | Install **NimBLE-Arduino** (h2zero) from Library Manager |
| Image download very slow | Use **Files → Start WiFi image download** instead of BLE |
| Can't join trap WiFi | SSID `SmartTrap_001`, password `trap12345` (`WIFI_AP_PASSWORD`) |
| Clock wrong | **Settings → Sync clock to phone time** |

---

## Contributing

Contributions are welcome! Please feel free to submit a Pull Request.

1. Fork the repository
2. Create your feature branch (`git checkout -b feature/AmazingFeature`)
3. Commit your changes (`git commit -m 'Add some AmazingFeature'`)
4. Push to the branch (`git push origin feature/AmazingFeature`)
5. Open a Pull Request

---

## License

This project is licensed under **Creative Commons Attribution-NonCommercial-ShareAlike 4.0 International (CC BY-NC-SA 4.0)**.

**You can:**
- Use for research and education
- Modify and build upon
- Share with others

**You must:**
- Give attribution (credit the original authors)
- Share modifications under the same license

**You cannot:**
- Use commercially without permission
- Remove attribution

See the [LICENSE](LICENSE) file for details. For commercial licensing, contact Penn State University.

---

## Acknowledgments

- **Penn State University** - Huck Institutes of the Life Sciences
- **CSIR-CRI Ghana** - Crops Research Institute
- **Seeed Studio** - XIAO ESP32S3 platform documentation
- **NSF INSECT NET** - Graduate training program inspiration

---

## Contact

**Project Lead:** Dr. Edward Idun Amoah  
**Institution:** Penn State University  
**Collaboration:** CSIR-CRI Ghana

---

<p align="center">
  <i>Part of the AI-Powered Monitoring and Modeling for Sustainable Fall Armyworm Management project</i>
</p>
