# Local Web Admin firmware update (OTA)

## Version and artifacts

Each workflow run generates one immutable version label:

v0.1.1-build-<GitHub run number>-<short commit SHA>

That exact label is used for the USB image, OTA BIN inside the archive, OTA ZIP filename, and GitHub artifact names.

The workflow publishes only two artifacts:

- ChatAI-TPIOS-<version>-USB-FLASH: merged image for first-time USB flashing. Never upload this through Web Admin OTA.
- ChatAI-TPIOS-<version>-OTA: the single OTA artifact. Its payload is one ZIP file named ChatAI-TPIOS-<version>-OTA.zip.

The OTA ZIP contains exactly one application-only BIN named ChatAI-TPIOS-<version>-OTA.bin. There is no separate OTA-BIN artifact.

GitHub wraps downloadable artifacts in an outer ZIP. The Web Admin accepts either the inner OTA ZIP or the downloaded GitHub artifact ZIP: it extracts the one nested ZIP when present, then extracts the one application BIN. Ambiguous archives containing multiple BIN/ZIP payload candidates are rejected. ZIP64, encrypted ZIP, and multi-disk ZIP are not supported. The generated inner OTA ZIP uses ZIP_STORED to avoid requiring decompression on iOS Safari.

## Upload flow

1. Connect the device to the home Wi-Fi and open Web Admin at the device IP or same-origin .local hostname.
2. Download the single ...-OTA artifact from the workflow run.
3. Select the downloaded ZIP in Web Admin. The browser unwraps the GitHub artifact ZIP if needed, extracts the OTA ZIP, validates the application BIN magic byte and streams only that BIN to POST /api/ota.
4. The server writes the image to the inactive OTA app partition in bounded 1 KiB chunks.
5. The server validates the ESP-IDF image with esp_ota_end() and calls esp_ota_set_boot_partition() only after validation succeeds.
6. The device restarts. Interrupted transfers and invalid images do not select the new partition.

## Web Admin page source

The station Web Admin page is embedded directly into the main firmware component from boards/chatai-tpios/web_admin.html. Its HTTP root handler serves this dedicated firmware asset, not the Wi-Fi provisioning component's wifi_configuration.html asset. This removes the station admin page's dependency on the mutable provisioning-page asset.

The root response sends explicit Cache-Control: no-store, no-cache, must-revalidate, max-age=0, Pragma: no-cache, and Expires: 0 headers. It also returns X-ChatAI-Admin-Source: firmware-embedded for diagnostics. The Wi-Fi provisioning portal continues to use its existing embedded page and routes.

## Partition layout and rollback

The pinned upstream defaults select the 16 MB partitions/v2/16m.csv table. It contains two 0x3F0000-byte OTA app slots and an 8 MB assets partition. The OTA handler asks ESP-IDF for the inactive update partition at runtime and checks its actual size; it does not hardcode partition offsets.

Rollback depends on the installed bootloader, partition table, and application validation path. The physical board's installed partition table has not been read back here; do not assume rollback is available until confirmed.

## Verification status

The source and workflow changes are subject to the next user-triggered GitHub Actions run. No Actions run, firmware build, Safari test, hardware OTA test, or physical partition-table readback has been initiated by the assistant. The changes must be verified on the user's device before treating OTA and refresh behavior as hardware-confirmed.
