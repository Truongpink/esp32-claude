# USB Recovery Installer

A separate USB recovery path for cases where Web Admin OTA cannot be used. It is generated from the same ESP-IDF build/version as the matching OTA BIN/ZIP; the OTA package remains application-only and unchanged.

The workflow reads ESP-IDF's generated flasher_args.json rather than guessing offsets. Packaging stops unless the generated partition CSV exactly matches the reviewed XiaoZhi v2 16 MB layout or an unknown flash offset is emitted.

The package includes generated bootloader, partition table, initial otadata, application, PHY init and any generated assets image. NVS at 0x9000 (0x4000 bytes) is deliberately excluded; any image overlapping NVS causes packaging to fail. Every payload has size and SHA-256 verification.

otadata is reinitialized so recovered ota_0 is selected. The existing ota_1 application image is not overwritten. No erase_flash command is used.

Distribution:
- Existing OTA BIN and one-file OTA ZIP remain unchanged.
- Actions artifact: chatai-tpios-usb-installer-<version>.
- Release asset: ChatAI-TPIOS-USB-Installer-v<version>.zip.
- Manifest records source commit, pinned XiaoZhi commit, firmware version, target, flash/PSRAM, flash arguments, offsets, sizes and SHA-256.

A successful workflow run and physical USB flash test are required before calling a package build-verified or hardware-verified. Never upload the USB package through Web Admin OTA. Use only on the matching ESP32-S3 16 MB ChatAI TPIOS board.
