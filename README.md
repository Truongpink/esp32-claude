# ChatAI TPIOS — ESP32-S3

Firmware project based on the upstream XiaoZhi ESP32 codebase, pinned to v2.6.0 for reproducible integration.

## Source baseline

- Upstream XiaoZhi source: 4de00aed740595a8713b01f8332b9b2cf30685bc.
- Target: ESP32-S3, 16 MB flash, 8 MB PSRAM.
- Display: SSD1306, 128×64, I²C address 0x3C.

## Firmware artifacts and version

Each manual firmware workflow run reserves the next integer version from `firmware-version.txt`. The same version is embedded in the application and used in the OTA and USB filenames.

- OTA Actions artifact: `chatai-tpios-<version>`; downloaded artifact contains the application-only BIN.
- OTA GitHub Release asset: `chatai-tpios-<version>.zip`; contains exactly one application-only BIN.
- USB Actions artifact: `chatai-tpios-usb-bin-<version>`; contains one merged USB BIN.
- USB GitHub Release asset: `ChatAI-TPIOS-<version>-USB.bin`; one raw merged image, flashed at address `0x00000000`.

**Important:** The USB BIN is for fresh installation/recovery, not OTA. It includes the bootloader, partition table, OTA metadata, application and generated assets at their ESP-IDF flash offsets. Its 0xFF-filled gap overwrites NVS at 0x9000–0xCFFF. Existing Wi-Fi credentials, API keys and NVS-backed settings will be erased and must be configured again after USB flashing. Never upload this BIN through Web Admin OTA.

## Web Admin asset

The station-mode Web Admin serves its own boards/chatai-tpios/web_admin.html asset embedded in the main firmware component. It no longer depends on the Wi-Fi component's wifi_configuration.html symbol. The provisioning portal still receives the same page through scripts/patch_wifi_portal.py, preserving its existing Wi-Fi setup routes.

The Web Admin root response uses explicit no-cache headers. The firmware-embedded page is served with its exact embedded length and a source-identification response header.

## Local Web Admin

When the ESP32-S3 is connected to the same Wi-Fi/LAN, open **http://chatai.local**. The device advertises its existing HTTP Web Admin through mDNS and does not require a fixed DHCP address. Client devices and the Wi-Fi network must support mDNS multicast; otherwise use the current IP shown by the router/device.

## OTA status

The station-mode POST /api/ota handler streams the application-only image to the inactive app partition, validates it with ESP-IDF, and selects the new boot partition only after validation. Source-level checks do not replace a physical OTA test.

## Build

The workflow remains manual-only: GitHub Actions → Build ChatAI TPIOS firmware → Run workflow. The assistant does not run Actions, build, flash or OTA.

The build fetches the pinned upstream XiaoZhi commit, applies the ChatAI overlay, embeds the Web Admin page, compiles for ESP32-S3 with ESP-IDF 6.1, creates the application-only OTA ZIP, and merges the complete flash image for the single-file USB BIN.

## USB installation

Use only the merged USB BIN matching the ChatAI TPIOS ESP32-S3 N16R8 board (16 MB Flash / 8 MB PSRAM).

Windows with Python and esptool 5.x:

```powershell
py -m pip install "esptool>=5,<6"
py -m esptool --chip esp32s3 --port COM5 --baud 460800 write-flash 0x0 ChatAI-TPIOS-<version>-USB.bin
```

Replace `COM5` with the board's actual port. Put the ESP32-S3 in download mode (hold BOOT, tap RESET, then release BOOT) before running the command. Alternatively, use Espressif Flash Download Tool and set the BIN address to `0x00000000`.

This is a full merged flash image. It intentionally resets NVS; configure Wi-Fi and API key again after the device boots. Confirm the selected file is the USB BIN, not the OTA application BIN. Never flash the USB BIN through Web Admin OTA.
