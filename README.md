# Akyldy Ferma — smart mini-farm

A desk-scale smart farm. A robotic arm picks a tomato, checks its colour and puts red (ripe) tomatoes into the main box and green ones into the waste box. Soil moisture is measured every 2 s and the pump waters the pot automatically. The grower controls everything from an IR remote, a desktop app or a Telegram bot that runs on Cloudflare Workers.

Final project for the course *Fundamentals of Cloud Technologies*.

![Top view of the farm](docs/media/farm-top.jpg)

Demo: [sorting run started from the desktop app (18 s)](docs/media/sorting-demo.mp4)

## What it does

- **Sorting.** The arm takes the tomato from its spot, holds it over a TCS3200 colour sensor for about 5 s, reads the colour every 150 ms and takes the majority vote. Red goes to the main box, green to the waste box. If the colour is not recognised, the tomato is put back.
- **Auto-watering.** When soil moisture drops below 40%, the pump runs for 2 s (about 50 ml), at most once a minute. At night (light below 60%) auto-watering is off.
- **AI eye.** An ESP32-CAM photographs the plant. The desktop app counts green, yellow and brown pixels offline. With internet, an AI model in the cloud writes a summary in Kazakh and reads the air temperature and humidity from a room thermometer in the frame (every 10 minutes).
- **Telegram bot.** Buttons: Readings, Photo + AI, Water, Check, Sort, Auto, Stop. A daily report with a photo arrives at 9:00. The bot only obeys a chat that entered the 4-digit PIN shown in the desktop app.
- **Works offline.** Watering, sorting and the IR remote work without internet. Only the bot and the AI need the cloud.

## Architecture

```mermaid
flowchart LR
    TG["Telegram app<br/>(grower's phone)"] <--> BOT["Telegram Bot API"]
    BOT <-->|webhook| W["Cloudflare Worker<br/>minifarm.ard-kz.workers.dev"]
    W <--> AI["AI model<br/>photo + thermometer"]
    APP["Laptop: AkyldyFerma app<br/>(Python, Windows)"] <-->|"HTTPS POST + JSON every 5 s<br/>commands come back in the reply"| W
    APP <-->|"USB Serial 115200, JSON lines"| UNO["Arduino Uno<br/>arm, sensors, pump"]
    APP <-->|"USB Serial 115200"| CAM["ESP32-CAM<br/>480x320 JPEG"]
```

Cloud endpoints used by the desktop app (all `POST`, JSON, header `x-key`):

| Endpoint | Purpose |
|---|---|
| `/api/sync` | readings every 5 s; the reply carries pending bot commands and the PIN |
| `/api/event` | events: watering, sorting, stop, daily report |
| `/api/analyze` | photo + pixel analysis → AI summary |
| `/api/meter` | photo of the thermometer → AI reads temperature and humidity |

The access key is not stored in this repository. Keep it in an environment variable (`FERMA_KEY`) and as a Worker secret.

## Hardware

| Part | Role | Pins (Arduino Uno) |
|---|---|---|
| 3 × MG996R + 1 × MG90S | arm: base, forward/back, up/down, gripper | D9, D10, D11, D12 |
| 5 V relay + submersible pump 3–5 V | watering | D8 |
| Resistive water/soil sensor | soil moisture, powered only while measuring | S → A1, + → A0 |
| TCS3200 | tomato colour | OUT A3, S2 A4, S3 A5 |
| Photoresistor | day / night | A2 |
| IR receiver + remote | buttons 1–5 and 0 (stop) | D6 |
| Two LEDs | red by day, green at night | D3, D4 |
| ESP32-CAM (OV2640) on ESP32-CAM-MB | plant photos over USB | — |

Power: Arduino and camera from the laptop USB; servos and pump from a separate 5 V 2 A charger. The pump line has a 1N4007 diode and a 1000 µF capacitor.

![Wiring diagram](docs/media/wiring.jpg)

## Repository layout

```
firmware/mini_ferma_arduino/   Arduino Uno sketch (FW 13): arm, sensors, pump, IR, serial protocol
firmware/ferma_camera/         ESP32-CAM sketch: JPEG snapshots over USB serial
config/nastroiki.json          backup of the board settings: poses, calibration, thresholds
docs/user-manual-kk.pdf        user manual (Kazakh)
docs/media/                    photo, wiring diagram, demo video
```

## Flashing the firmware

1. Arduino IDE, board **Arduino Uno**. Libraries: `Servo`, `IRremote` 4.x (Armin Joachimsmeyer). Upload `firmware/mini_ferma_arduino`.
2. Board **AI Thinker ESP32-CAM**, core `esp32` (Espressif) 2.x or 3.x. Upload `firmware/ferma_camera` through the ESP32-CAM-MB programmer.
3. Windows may need the CH340 USB driver: [official WCH download](https://www.wch-ic.com/downloads/CH341SER_EXE.html).

Poses and calibration live in the Uno EEPROM. `config/nastroiki.json` is a backup the desktop app can restore.

## Serial protocol (Arduino Uno, 115200)

The board sends JSON lines: `{"t":"st",...}` status 4 times a second, plus `moist`, `color`, `vote`, `start`, `done`, `ir` events. Main commands:

| Command | Action |
|---|---|
| `run 1` … `run 5` | check, water, show result, sort, auto (same as remote buttons 1–5) |
| `!` | stop immediately, pump off |
| `m?` / `c?` / `st?` / `cfg?` | read moisture / colour / status / settings |
| `s1 90`, `s2 +5` | move one servo |
| `go <pose>`, `save <pose>` | go to / record a pose (`home`, `fa`, `fg`, `scan`, `b1`, `b3`, …) |
| `cal air`, `cal water`, `cal red`, `cal green`, `cal empty` | calibrate sensors |
| `lcal dark`, `lcal bright`, `night 1 60` | light sensor and night threshold |
| `dry 40`, `pumpms 2000`, `autow 1` | watering threshold, pump time, auto-watering |

ESP32-CAM: `snap` (or `snap 1` with flash) returns `JPG <bytes>` followed by the JPEG; `flip 0|1` rotates the image.

## Current calibration (from `config/nastroiki.json`)

| Setting | Value |
|---|---|
| Soil sensor raw value: dry / in water | 2 / 709 |
| Watering threshold, pump time | 40%, 2000 ms |
| Night threshold | light below 60% |
| Colour references, red/green share per 1000: red tomato | 218 / 168 |
| Colour references: green tomato | 149 / 235 |

## Not in this repository yet

- Source of the desktop app `AkyldyFerma` (Python, `ferma_app.py` and `ui.html`). The compiled `.exe` is left out on purpose because it contains the cloud access key.
- Source of the Cloudflare Worker (Telegram bot, AI calls).
- `terraform/` describing the Cloudflare resources.
