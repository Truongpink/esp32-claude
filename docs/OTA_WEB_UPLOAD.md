# Local Web Admin firmware update (OTA)

This document describes the OTA implementation added to the run-8 source snapshot.

## Firmware artifacts

The build publishes three separate outputs:

- `ChatAI-TPIOS-v0.1.1-USB-FLASH.bin`: merged image for first-time USB flashing. It contains bootloader, partition table, OTA data, assets and application; **never upload this file through Web Admin OTA**.
- `ChatAI-TPIOS-v0.1.1-OTA.bin`: application-only ESP-IDF image for Web Admin OTA.
- `ChatAI-TPIOS-v0.1.1-OTA.zip`: ZIP containing exactly the application-only OTA BIN. The ZIP is stored without compression so it can be parsed on iOS Safari without requiring a native decompression library. The downloadable GitHub Actions `OTA-ZIP` artifact contains both the OTA BIN and this ZIP; GitHub wraps artifacts in an outer ZIP, and the Web Admin selects the single OTA BIN from that downloaded archive. The Web Admin also supports ordinary DEFLATE ZIP entries when the browser exposes `DecompressionStream('deflate-raw')`.

## Upload flow

1. Connect the device to the home Wi-Fi and open its Web Admin at the device IP or same-origin `.local` hostname.
2. Choose an application-only `.bin`, the direct OTA `.zip`, or the downloaded GitHub `OTA-ZIP` artifact archive. ZIP files with multiple BIN candidates are rejected unless one has an OTA-identifying filename. Merged USB images are excluded.
3. The browser extracts the selected BIN locally and checks the ESP image magic byte before upload. The ESP32 receives only the BIN at `POST /api/ota`; it never receives the ZIP archive.
4. The server streams the request body to the inactive OTA app partition in bounded 1 KiB chunks. It does not buffer the full firmware in RAM.
5. The server verifies that the upload fits the actual inactive OTA partition, then calls `esp_ota_end()` for ESP-IDF image validation.
6. Only after image validation succeeds does it call `esp_ota_set_boot_partition()` and restart. Interrupted transfers and invalid images do not select the new partition.

## Partition layout and rollback

The pinned upstream defaults select the 16 MB `partitions/v2/16m.csv` table. It contains two 0x3F0000-byte OTA app slots and an 8 MB assets partition. The handler asks ESP-IDF for the inactive update partition at runtime and checks its actual size; it does not hardcode partition offsets.

The upstream defaults enable `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y`. Rollback only works when the installed bootloader and partition table are compatible and the newly booted application reaches the upstream image-validation confirmation point. The actual partition table installed on the user's physical board has not been read back or verified. Do not assume rollback is available until the installed layout is confirmed.

## Security and limitations

There is no PIN or login. Any device that can reach the ESP32 Web Admin on the same LAN may upload firmware. Origin checking is a browser CSRF mitigation, not authentication. Same-origin requests to the device IP and `.local` hostname are accepted.

The server uses plain HTTP. Use only a trusted private LAN; do not forward port 80 to the Internet or expose the device to an untrusted Wi-Fi network. The handler validates ESP-IDF image structure but does not add a publisher-specific cryptographic signature. Only upload firmware from the trusted ChatAI TPIOS build process.

## Verification status

Source-level implementation and workflow artifact definitions are present. No GitHub Actions build, browser test, hardware OTA test, flash operation or physical partition-table readback has been run yet. Therefore OTA is **not yet hardware-verified**.
