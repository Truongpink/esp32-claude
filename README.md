# ChatAI TPIOS — ESP32-S3

Firmware project based on XiaoZhi ESP32 v2.6.0, pinned to 4de00aed740595a8713b01f8332b9b2cf30685bc.

Target: ESP32-S3, 16 MB Flash, 8 MB PSRAM. Display: SSD1306 128×64, I²C 0x3C.

## OTA package
- Actions artifact: chatai-tpios-<version>; downloaded ZIP contains the application BIN directly.
- Release asset: chatai-tpios-<version>.zip; contains exactly one application-only BIN.
- Use this package through Web Admin OTA. OTA packaging remains unchanged.

## USB recovery package
- Actions artifact: chatai-tpios-usb-installer-<version>.
- Release asset: ChatAI-TPIOS-USB-Installer-v<version>.zip.
- Includes bootloader, partition table, initial OTA metadata, application, PHY init and any generated assets image at ESP-IDF-generated offsets.
- Includes manifest hashes and a cross-platform Python installer.
- NVS at 0x9000 is deliberately excluded; OTA selection metadata is reinitialized to select ota_0.
- Never upload the USB package through Web Admin OTA. Use only on the matching 16 MB ChatAI TPIOS board.

## Build
The workflow is manual-only: GitHub Actions → Build ChatAI TPIOS firmware → Run workflow. The assistant does not run Actions, builds, flashing or OTA.
