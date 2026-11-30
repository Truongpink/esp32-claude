# Local Web Admin firmware update (OTA)

## Firmware package

Each workflow run reserves the next sequential version from `firmware-version.txt` and builds:

- Direct GitHub Release asset: `chatai-tpios-N.zip`
- The ZIP contains exactly one file: `chatai-tpios-N.bin`
- The BIN is an ESP-IDF application image for OTA, not a merged USB-flash image.

The workflow does not generate or publish a USB-FLASH image, does not publish a separate BIN asset, and does not upload the ZIP through `actions/upload-artifact`.

Download the ZIP asset directly from the GitHub Release linked in the workflow run summary. This avoids GitHub Actions artifact packaging, which wraps an uploaded ZIP in an additional outer ZIP. The Web Admin accepts the direct OTA ZIP and extracts its single BIN before upload.

The generated ZIP is stored without compression for iOS Safari compatibility. The packaging step checks that the archive contains exactly one entry with the expected BIN filename and matching file size.

## Upload flow

1. Connect the device to home Wi-Fi and open Web Admin at the device IP or same-origin `.local` hostname.
2. Open the direct `chatai-tpios-N.zip` asset from the GitHub Release.
3. Select the ZIP in Web Admin. The browser extracts the one application BIN, validates the ESP-IDF image magic byte, and streams only that BIN to `POST /api/ota`.
4. The server writes the image to the inactive OTA app partition in bounded 1 KiB chunks.
5. The server validates the image with `esp_ota_end()`, then selects the target partition with `esp_ota_set_boot_partition()`.
6. The device restarts. The success response means the BIN was validated, written, and selected for the next boot; it does not by itself prove that the new firmware completed booting.
7. After the device reconnects, reload Web Admin and check the reported firmware version, running partition, boot partition, and OTA state. The page response also includes `X-ChatAI-Firmware-Version` and `X-ChatAI-Admin-Source: firmware-embedded` headers for diagnostics.

## Web Admin page source

The station Web Admin page is embedded directly into the main firmware component from `boards/chatai-tpios/web_admin.html`. Its HTTP root handler serves this firmware asset, not the Wi-Fi provisioning component's `wifi_configuration.html` asset.

The root response sends explicit no-cache headers. The status endpoint also sends `Cache-Control: no-store` and reports the running and selected boot partitions. This helps distinguish a stale browser response from a device that actually booted the previous firmware.

## OTA rollback

ESP-IDF application rollback can revert to the previous app if the new app resets before its rollback confirmation point. The default ESP-IDF mode confirms the app during system startup before `app_main`; an application-controlled confirmation mode instead requires an explicit `esp_ota_mark_app_valid_cancel_rollback()` after diagnostics.

The workflow does not run on-device tests, and the actual bootloader configuration and installed partition table have not been read back from the board. Use the Web Admin partition/state diagnostics and serial boot log to establish whether a reported version change is a real boot rollback or a page/host mismatch. Do not treat the HTTP upload response alone as proof that the new app is running.

## Verification status

The workflow and source changes require a user-triggered GitHub Actions run and a physical OTA test. No Actions run, firmware build, flash, OTA, Safari test, or hardware verification has been initiated by the assistant.
