# USB Recovery Installer

A separate USB recovery path for cases where Web Admin OTA cannot be used. It is generated from the same ESP-IDF build/version as the matching OTA BIN/ZIP; the OTA package remains application-only and unchanged.

The workflow reads ESP-IDF's generated flasher_args.json rather than guessing offsets. Packaging stops unless the generated partition CSV exactly matches the reviewed XiaoZhi v2 16 MB layout or an unknown flash offset is emitted.

The package is a multi-segment installer, not a single raw merged BIN. It requires generated bootloader, partition table, initial otadata, application and assets images; packaging fails if any required segment is missing. PHY init is optional and is copied only if ESP-IDF includes it in `flasher_args.json`. NVS at 0x9000 (0x4000 bytes) is deliberately excluded; any image overlapping NVS causes packaging to fail. Every payload has size and SHA-256 verification.

otadata is reinitialized so recovered ota_0 is selected. The existing ota_1 application image is not overwritten. No erase_flash command is used.

Distribution:
- Existing OTA BIN and one-file OTA ZIP remain unchanged.
- Actions artifact: chatai-tpios-usb-installer-<version>. The downloaded GitHub Artifact ZIP extracts directly to `install_usb.py`, `manifest.json`, `README_USB.md`, and `payload/*.bin` (no second ZIP).
- Release asset: ChatAI-TPIOS-USB-Installer-v<version>.zip. Extract this standalone USB ZIP once to get the same installer files.
- Manifest records source commit, pinned XiaoZhi commit, firmware version, target, flash/PSRAM, flash arguments, offsets, sizes and SHA-256.

NVS preservation is achieved by writing explicit address-offset segments through the installer; a single contiguous merged BIN flashed at 0x0 is intentionally not produced because its 0xFF gap would overwrite NVS. A successful workflow run and physical USB flash test are required before calling a package build-verified or hardware-verified. Never upload the USB package through Web Admin OTA. Use only on the matching ESP32-S3 16 MB ChatAI TPIOS board.

## Rebuild USB for an existing OTA release without incrementing the firmware version

If an OTA release exists but its USB packaging failed, use the separate manual workflow **Build ChatAI TPIOS USB recovery package**. Enter the existing firmware version and its recorded firmware source commit. It rebuilds the matching application and USB flash payload, uploads a dedicated Actions artifact, and attaches the USB ZIP to the existing GitHub Release. It does not reserve a new firmware version, modify the OTA ZIP, or run OTA. The workflow stops if the requested version does not match firmware-version.txt, the source commit is not an ancestor, firmware source files changed after that baseline, or the corresponding release tag is missing.
