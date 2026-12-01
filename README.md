# ChatAI TPIOS — ESP32-S3

Firmware project based on the upstream XiaoZhi ESP32 codebase, pinned to v2.6.0 for reproducible integration.

## Source baseline

- ChatAI TPIOS source baseline: run #8, commit 0d9e8893cb310b5120936a9fd5f2a7566656d988.
- Upstream XiaoZhi source: 4de00aed740595a8713b01f8332b9b2cf30685bc.
- Target: ESP32-S3, 16 MB flash, 8 MB PSRAM.
- Display: SSD1306, 128×64, I²C address 0x3C.
- Gemini Live integration from the run-8 source remains in place.

## Firmware artifacts and version

Each manual workflow run reserves the next integer version from `firmware-version.txt`. The same version is embedded in the application and used in the OTA BIN filename, Actions artifact name, and Release ZIP filename.

The GitHub Actions Artifacts list publishes the firmware artifact:

- Artifact: `chatai-tpios-<version>`
- Downloaded artifact ZIP contains the application BIN directly at its root: `chatai-tpios-<version>.bin`.
- Extract the downloaded ZIP once. There is no ZIP nested inside it.

The GitHub Release also publishes the same firmware ZIP named `chatai-tpios-<version>.zip`, containing exactly one application-only BIN with the same version.

Never upload a USB-FLASH merged image through OTA.

## Web Admin asset

The station-mode Web Admin serves its own boards/chatai-tpios/web_admin.html asset embedded in the main firmware component. It no longer depends on the Wi-Fi component's wifi_configuration.html symbol. The provisioning portal still receives the same page through scripts/patch_wifi_portal.py, preserving its existing Wi-Fi setup routes.

The Web Admin root response uses explicit no-cache headers. The firmware-embedded page is served with its exact embedded length and a source-identification response header.

## Local Web Admin

When the ESP32-S3 is connected to the same Wi-Fi/LAN, open **http://chatai.local**. The device advertises its existing HTTP Web Admin through mDNS and does not require a fixed DHCP address. Client devices and the Wi-Fi network must support mDNS multicast; otherwise use the current IP shown by the router/device.

## OTA status

The station-mode POST /api/ota handler streams the application-only image to the inactive app partition, validates it with ESP-IDF, and selects the new boot partition only after validation. Source-level checks do not replace a physical OTA test.

## Build

The workflow remains manual-only: GitHub Actions → Build ChatAI TPIOS firmware → Run workflow. The assistant does not run Actions, build, flash or OTA.

The build fetches the pinned upstream XiaoZhi commit, applies the ChatAI overlay, embeds the Web Admin page, compiles for ESP32-S3 with ESP-IDF 6.1, and creates the application BIN and matching firmware ZIP.


## USB recovery installer

The manual firmware workflow also publishes a separate USB recovery package for the matching ESP32-S3 N16R8 board:

- Actions artifact: chatai-tpios-usb-installer-<version>
- GitHub Release asset: ChatAI-TPIOS-USB-Installer-v<version>.zip
- Includes the ESP-IDF-generated bootloader, partition table, OTA metadata, application, PHY init and any generated assets image, with exact flash offsets and SHA-256 manifest.
- The NVS partition at 0x9000 is deliberately excluded to preserve Wi-Fi credentials, Gemini API key and other stored settings. OTA selection metadata is reset to select ota_0.
- The USB ZIP is a recovery installer, not an OTA file. Never upload it through Web Admin OTA.
- See docs/baseline/USB_RECOVERY_INSTALLER.md and scripts/USB_INSTALL_README.md for safety details and installation steps.
