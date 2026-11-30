# ChatAI TPIOS — ESP32-S3

Firmware project based on the upstream XiaoZhi ESP32 codebase, pinned to **v2.6.0** for reproducible integration.

## Source baseline

- ChatAI TPIOS source baseline: run #8, commit `0d9e8893cb310b5120936a9fd5f2a7566656d988`.
- Upstream XiaoZhi source: `4de00aed740595a8713b01f8332b9b2cf30685bc`.
- Target: ESP32-S3, 16 MB flash, 8 MB PSRAM.
- Display: SSD1306, 128×64, I²C address 0x3C.
- Audio: speaker I²S pins 15/16/7 and amplifier enable GPIO17 are source-reported; microphone GPIOs remain provisional.
- Gemini Live integration from the run-8 source remains in place; this OTA change does not replace the voice backend.

## Firmware artifacts

The manual GitHub Actions workflow publishes three distinct artifacts:

1. `ChatAI-TPIOS-v0.1.1-USB-FLASH` — merged BIN for USB flashing.
2. `ChatAI-TPIOS-v0.1.1-OTA-BIN` — application-only BIN for Web Admin OTA.
3. `ChatAI-TPIOS-v0.1.1-OTA-ZIP` — ZIP containing the application-only BIN for Web Admin OTA.

Do not upload the USB-FLASH merged image through OTA. The Web Admin accepts application-only BIN and ZIP. The ZIP is extracted in the browser before the BIN is streamed to the ESP32.

## OTA status

The run-8 source now contains a station-mode `POST /api/ota` handler, bounded streaming writes to the inactive app partition, ESP-IDF image validation, and boot-partition selection only after validation. The build workflow is configured to publish both OTA formats.

This is source-level implementation only. No GitHub Actions run, firmware build, browser test, physical OTA test, or partition-table readback has been performed. Do not treat OTA as verified until the user runs the workflow and tests it on hardware.

## Build

The workflow remains manual-only: GitHub Actions → Build ChatAI TPIOS firmware → Run workflow. The assistant does not run Actions, build, flash or OTA unless the user explicitly authorizes it.

The build fetches the pinned upstream XiaoZhi commit, applies the ChatAI overlay, compiles for ESP32-S3 with ESP-IDF 6.1, and creates both the merged USB image and the application-only OTA image.
