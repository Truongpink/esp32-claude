# ChatAI TPIOS — ESP32-S3

Firmware project based on the upstream XiaoZhi ESP32 codebase, pinned to v2.6.0 for reproducible integration.

## Source baseline

- ChatAI TPIOS source baseline: run #8, commit 0d9e8893cb310b5120936a9fd5f2a7566656d988.
- Upstream XiaoZhi source: 4de00aed740595a8713b01f8332b9b2cf30685bc.
- Target: ESP32-S3, 16 MB flash, 8 MB PSRAM.
- Display: SSD1306, 128×64, I²C address 0x3C.
- Gemini Live integration from the run-8 source remains in place.

## Firmware artifacts and version

Each manual workflow run creates one version string from the project release label, GitHub Actions run number, and source commit short SHA:

v0.1.1-build-<run-number>-<short-sha>

The same version is used in all generated firmware filenames and artifact names.

Exactly two artifacts are published:

1. ChatAI-TPIOS-<version>-USB-FLASH — merged BIN for first-time USB flashing.
2. ChatAI-TPIOS-<version>-OTA — the only OTA artifact. Download it and upload the downloaded ZIP to Web Admin. The GitHub artifact download is an outer ZIP containing the OTA ZIP; Web Admin extracts both layers and then uploads the single application-only BIN.

The inner OTA ZIP contains exactly one file:
ChatAI-TPIOS-<version>-OTA.bin

Never upload the USB-FLASH merged image through OTA.

## Web Admin asset

The station-mode Web Admin serves its own boards/chatai-tpios/web_admin.html asset embedded in the main firmware component. It no longer depends on the Wi-Fi component's wifi_configuration.html symbol. The provisioning portal still receives the same page through scripts/patch_wifi_portal.py, preserving its existing Wi-Fi setup routes.

The Web Admin root response uses explicit no-cache headers. The firmware-embedded page is served with its exact embedded length and a source-identification response header.

## OTA status

The station-mode POST /api/ota handler streams the application-only image to the inactive app partition, validates it with ESP-IDF, and selects the new boot partition only after validation. Source-level checks do not replace a physical OTA test.

## Build

The workflow remains manual-only: GitHub Actions → Build ChatAI TPIOS firmware → Run workflow. The assistant does not run Actions, build, flash or OTA.

The build fetches the pinned upstream XiaoZhi commit, applies the ChatAI overlay, embeds the Web Admin page, compiles for ESP32-S3 with ESP-IDF 6.1, and creates the merged USB image plus the single OTA ZIP artifact.
