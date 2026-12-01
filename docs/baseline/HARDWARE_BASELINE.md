# Hardware Baseline

## Target

- Product family: mini ESP32-S3 N16R8 voice board, described by project references as SparkleIoT XH-S3E-AI V1.0.
- MCU: ESP32-S3, 16 MB flash, 8 MB PSRAM.
- Display: OLED 128×64, I²C, configured SSD1306 at address 0x3C.
- Board profile: `firmware/board/chatai-tpios/`.

## GPIO map from current source

| Function | GPIO | Evidence |
|---|---:|---|
| Microphone WS/SCK/DIN | 4/5/6 | Source candidate only; upstream board issue reports conflicting results |
| Speaker DOUT/BCLK/LRCK | 7/15/16 | Source candidate; prior upstream reports suggest working, but board-specific confirmation still required |
| Amplifier enable | 17 HIGH | Source and user-observed boot log previously reported HIGH |
| RGB LED | 48 | Source configuration; WS2812 GRB/RMT noted in project logs |
| BOOT | 0 | Source configuration; active-low button |
| PTT/touch button | 43 | Source configuration; exact electrical behavior should be checked against PCB |
| Volume up/down | 40/39 | Source configuration; active-low in prior board logs |
| OLED SDA/SCL | 41/42 | Source configuration |
| Lamp/MCP test | 18 | Source-only peripheral definition |

## Audio rates

- Microphone input configured as 16,000 Hz.
- Speaker output configured as 24,000 Hz for Gemini Live native PCM.
- I²S simplex mode selected.
- Gemini output is expected as mono PCM16 at 24 kHz.
- These source settings do not by themselves prove actual microphone pin wiring or acoustic quality.

## Power and battery constraints

The board is powered from the separate 5 V boost/charge board using 5 V to VIN and GND to GND. Battery percentage/low-battery reporting is paused: there is no confirmed battery telemetry signal in the current two-wire arrangement. Do not add sensors, modules, wires or components, and do not infer battery percentage from supply voltage without a proven measurement path.

## Hardware safety

Do not change pin assignments, I²S rates, display bus, amplifier control, partition table or power assumptions without checking the exact PCB revision and preserving the user's known-good wiring. GPIO 4/5/6 microphone mapping is explicitly provisional.
