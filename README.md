# Akyldy Ferma: smart mini-farm

A desk-scale smart farm. A robotic arm picks up a tomato, checks its colour and sorts it: ripe red tomatoes go to the main box, green ones to the waste box. The soil sensor is read every 2 seconds, and the pump waters the pot when the soil gets dry. The farm is controlled from an IR remote, a desktop app or a Telegram bot that runs on Cloudflare Workers.

Final project for the course Internet of Things.

![Top view of the farm](docs/media/farm-top.jpg)

Demo video, 18 seconds: [sorting started from the desktop app](docs/media/sorting-demo.mp4).

Simulation: [the same firmware in Wokwi](https://wokwi.com/projects/482136090767888385).

## What it does

- **Sorting.** The arm takes the tomato from its spot and holds it over a TCS3200 colour sensor for about 5 seconds. The board reads the colour every 150 ms and takes the majority. Red goes to the main box, green to the waste box. If the colour is not recognised, the tomato goes back to its spot.
- **Auto-watering.** When soil moisture drops below 40%, the pump runs for 2 seconds, at most once a minute. The app counts that as about 50 ml, using the pump rating of 25 ml/s. At night, when light is below 60%, auto-watering is off.
- **AI eye.** An ESP32-CAM photographs the plant, and the desktop app counts green, yellow and brown pixels by itself. With internet, Llama 4 Scout 17B on Cloudflare Workers AI writes a summary in Kazakh and names the fruits it sees and whether they are ripe. If the optional `GEMINI_KEY` secret is set, the summary and the thermometer reading go to Gemini first and Workers AI is the backup. Every 10 minutes it also reads air temperature and humidity from a room thermometer in the frame. Llama 3.2 11B Vision is the fallback model.
- **Telegram bot** [@Robo_Ferma_bot](https://t.me/Robo_Ferma_bot). Buttons: Readings, Photo + AI, Water, Check, Sort, Auto, Stop. A daily report with a photo comes at 9:00. The bot only obeys a chat that entered the 4-digit PIN shown in the desktop app.
- **Works offline.** Watering, sorting and the IR remote work without internet. Only the bot and the AI need the internet.

## Architecture

```mermaid
flowchart LR
    TG["Telegram app<br/>grower's phone"] <--> BOT["Telegram Bot API"]
    BOT <-->|webhook| W["Cloudflare Worker<br/>minifarm.ard-kz.workers.dev"]
    W <--> AI["Workers AI<br/>Llama 4 Scout 17B"]
    W <--> DO["Durable Object<br/>PIN, chats, command queue"]
    CRON["Cron Trigger<br/>04:00 UTC"] --> W
    APP["Laptop: AkyldyFerma app<br/>Python, Windows"] <-->|"HTTPS POST + JSON every 5 s<br/>bot commands come back in the reply"| W
    APP <-->|"USB serial 115200, JSON lines"| UNO["Arduino Uno<br/>arm, sensors, pump"]
    APP <-->|"USB serial 115200"| CAM["ESP32-CAM<br/>480x320 JPEG"]
```

The desktop app sends `POST` requests with JSON and an `x-key` header to four endpoints:

- `/api/sync` every 5 seconds. Readings go up, pending bot commands and the PIN come back.
- `/api/event` for watering, sorting, stop and the daily report.
- `/api/analyze` with the photo and pixel counts. Returns the AI summary.
- `/api/meter` with a thermometer photo. Returns temperature and humidity.

Cloudflare services in use: Workers, Workers AI, Durable Objects with SQLite storage, Cron Triggers and Secrets. MQTT and WebSocket are not used. Statistics and charts stay on the laptop.

The access key is not stored in this repository. Keep it in the `FERMA_KEY` environment variable and as a Worker secret.

## Hardware

| Part | Role | Arduino Uno pins |
|---|---|---|
| 3 × MG996R, 1 × MG90S | arm: base, forward-back, up-down, gripper | D9, D10, D11, D12 |
| 5 V relay and a 3-5 V submersible pump | watering | D8 |
| Resistive soil sensor | soil moisture, powered only while measuring | S to A1, + to A0 |
| TCS3200 | tomato colour | OUT A3, S2 A4, S3 A5 |
| Photoresistor | day and night | A2 |
| IR receiver and remote | buttons 1-5, button 0 stops | D6 |
| Two LEDs | red by day, green at night | D3, D4 |
| ESP32-CAM with OV2640 on an ESP32-CAM-MB board | plant photos | USB to the laptop |

The Arduino and the camera are powered from the laptop USB. Servos and pump run from a separate 5 V 2 A charger. The pump line has a 1N4007 diode and a 1000 µF capacitor.

![Wiring diagram](docs/media/wiring.jpg)

The same circuit drawn in Fritzing: [PNG](docs/schematic/mini_ferma_fritzing.png), [SVG](docs/schematic/mini_ferma_fritzing.svg).

## Repository layout

```
firmware/mini_ferma_arduino/   Arduino Uno sketch, firmware 13: arm, sensors, pump, IR, serial protocol
firmware/ferma_camera/         ESP32-CAM sketch: JPEG snapshots over USB serial
firmware/system_test/          step-by-step check of every sensor and motor over Serial Monitor
worker/src/index.js            Cloudflare Worker: Telegram bot, AI analysis, command queue, 9:00 report
app/                           desktop app: ferma_app.py, ui.html, requirements.txt
terraform/                     Cloudflare Worker as code: module farm_worker, dev and prod
config/nastroiki.json          backup of the board settings: poses, calibration, thresholds
docs/user-manual-kk.pdf        user manual in Kazakh
docs/media/                    photo, wiring diagram, demo video
docs/schematic/                Fritzing schematic, PNG and SVG
```

## Flashing the firmware

1. In Arduino IDE pick the board **Arduino Uno** and install the `Servo` and `IRremote` 4.x libraries. Upload `firmware/mini_ferma_arduino`.
2. Pick the board **AI Thinker ESP32-CAM** with the Espressif `esp32` core 2.x or 3.x. Upload `firmware/ferma_camera` through the ESP32-CAM-MB programmer.
3. Windows may need the CH340 USB driver from the [WCH site](https://www.wch-ic.com/downloads/CH341SER_EXE.html).

Poses and calibration are stored in the Uno EEPROM. `config/nastroiki.json` is a backup that the desktop app can restore.

To try the firmware without hardware, open the [Wokwi project](https://wokwi.com/projects/482136090767888385) and press the green play button. It runs the same sketch on an Arduino Uno with four servos, a relay, two LEDs, the IR remote and a light sensor. An LED stands in for the pump and a slider for the soil sensor. The TCS3200 colour sensor is a custom chip written in C.

## Running the desktop app from source

```bash
pip install -r app/requirements.txt
FERMA_KEY=... python app/ferma_app.py
```

Python 3.12. The app opens `http://127.0.0.1:47615/` in the browser and finds the Arduino and the camera on USB by itself. Without `FERMA_KEY` the farm works locally, but the bot and the AI are off.

## Infrastructure as code

The Worker is described in Terraform in [terraform/](terraform/README.md). A module `farm_worker` creates the script with its secrets and logs, the workers.dev URL, the Workers AI and Durable Object bindings and the 9:00 report trigger. The `dev` and `prod` workspaces keep separate state.

## Serial protocol

The Arduino Uno talks at 115200 baud. It sends JSON lines: a `{"t":"st",...}` status 4 times a second and the events `moist`, `color`, `vote`, `start`, `done`, `ir`. Main commands:

| Command | Action |
|---|---|
| `run 1` to `run 5` | check, water, show result, sort, auto. Same as remote buttons 1-5 |
| `!` | stop at once, pump off |
| `m?`, `c?`, `st?`, `cfg?` | read moisture, colour, status, settings |
| `s1 90`, `s2 +5` | move one servo |
| `go <pose>`, `save <pose>` | go to or record a pose: `home`, `fa`, `fg`, `scan`, `b1`, `b3` and others |
| `cal air`, `cal water`, `cal red`, `cal green`, `cal empty` | calibrate sensors |
| `lcal dark`, `lcal bright`, `night 1 60` | light sensor and night threshold |
| `dry 40`, `pumpms 2000`, `autow 1` | watering threshold, pump time, auto-watering |

The ESP32-CAM answers `snap` with `JPG <bytes>` and then the JPEG. `snap 1` turns the flash on, `flip 0` and `flip 1` rotate the image.

## Current calibration

Values from `config/nastroiki.json`:

- soil sensor raw value: 2 when dry, 709 in water;
- watering threshold 40%, pump time 2000 ms;
- night starts when light is below 60%;
- colour references, red and green share per 1000: red tomato 218 and 168, green tomato 149 and 235.

## Not in this repository

- The compiled `AkyldyFerma_v10.exe`. It is left out on purpose because it contains the access key.
