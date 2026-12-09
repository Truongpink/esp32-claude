# ChatAI TPIOS — USB factory install and Web Admin OTA

## Firmware files

Each user-triggered workflow run reserves the next sequential version from `firmware-version.txt` and publishes exactly two firmware assets in the GitHub Release:

- `ChatAI-TPIOS-N-USB.bin` — one merged factory image for first-time USB installation.
- `chatai-tpios-N.zip` — Web Admin OTA package containing exactly one application-only file, `chatai-tpios-N.bin`.

No separate bootloader, partition-table, OTA-data, helper script, CSV, or standalone OTA BIN is published.

## First installation / repartition through USB

1. Download `ChatAI-TPIOS-N-USB.bin` from the GitHub Release.
2. Open [Heylily ESP32 Local Flash Tool](https://heylily.net/flashtool/) in a supported desktop browser.
3. Select the USB factory BIN and flash the ESP32-S3 N16R8.
4. The merged image is intended to be written at flash offset `0x0`. It is created from the ESP-IDF build's `flash_args`, preserving the configured addresses for bootloader, partition table, OTA initialization data and OTA0 application.
5. Restart the board and allow the newly installed firmware to boot.

### Factory-install data impact

A raw single BIN starts at `0x0`; the unused address gaps between its embedded images are padded with `0xFF`. Flashing it therefore resets the NVS, PHY-init and PromptStore regions that lie in those gaps. Wi-Fi credentials and stored prompts/configuration may need to be entered again.

The workflow does not issue a full-chip `erase_flash`. The merged image ends at the end of the OTA0 application image and does not intentionally write the memory or Assets partitions above that point. This is a factory migration image, not a data-preserving OTA update.

## Subsequent updates through Web Admin OTA

1. Connect the device to Wi-Fi and open Web Admin at its device IP or same-origin `.local` hostname.
2. Download the direct `chatai-tpios-N.zip` Release asset.
3. Select the ZIP in Web Admin. The browser extracts the one application BIN, validates the ESP-IDF image magic byte, and streams only that BIN to `POST /api/ota`.
4. The server writes the image to the inactive OTA app partition in bounded 1 KiB chunks.
5. The server validates the image with `esp_ota_end()`, then selects the target partition with `esp_ota_set_boot_partition()`.
6. The device restarts. After reconnecting, reload Web Admin and check the reported firmware version, running partition, boot partition, and OTA state.

The OTA ZIP remains an application-only update package. It does not contain or rewrite the bootloader or partition table; those are established by the USB factory installation.

## Web Admin and verification notes

The station Web Admin page is embedded directly into the main firmware component from `boards/chatai-tpios/web_admin.html`. Its HTTP root handler serves this firmware asset.

The workflow validates the merged USB image's bootloader and OTA0 application headers, checks that the application fits its OTA partition, and ensures the merged file does not cross the OTA1 start address. It also validates the OTA ZIP contains exactly one BIN with the expected name and size.

The Heylily page publicly documents a single `.bin` file picker, but its public page text does not expose the implementation's flash-offset setting. The USB image is therefore built as the standard ESP-IDF raw merged image for offset `0x0`; the actual browser-based flash operation still requires the user's physical test.

No GitHub Actions run, firmware build, physical USB flash, OTA, or hardware verification is initiated by this source change. A user-triggered workflow run and first-install test are required.
