# ChatAI TPIOS USB Recovery Installer

This is an NVS-preserving multi-segment recovery package, not a single raw merged BIN. Extract the package and run `install_usb.py`; do not flash any payload BIN individually.

Generated from the same ESP-IDF build and firmware version as the matching OTA package. For the ChatAI TPIOS ESP32-S3 N16R8 board (16 MB Flash / 8 MB PSRAM) and reviewed XiaoZhi v2 16 MB partition layout only.

## Data preservation

- NVS at 0x9000 (0x4000 bytes) is deliberately excluded and never written. Wi-Fi credentials, Gemini API key and NVS-backed settings should remain stored.
- Bootloader, partition table, initial OTA metadata, application and generated assets image are required and written at ESP-IDF-generated offsets. PHY init is included only if ESP-IDF emits a separate flash image for it; the current build's flash manifest does not emit one.
- OTA metadata is reinitialized so the recovered application in ota_0 is selected. The ota_1 application image is not overwritten.
- No erase_flash command is used. This is not an OTA image. Never upload this ZIP to Web Admin OTA.
- Do not use on another board or a different partition layout.

## Requirements

USB data cable, Python 3.10+, and esptool 5.x.

Windows: open Command Prompt in the extracted folder; run py -m pip install "esptool>=5,<6". Find the COM port in Device Manager. Hold BOOT, tap RESET (or reconnect USB while holding BOOT), then release BOOT. Run py install_usb.py --port COM5 (replace COM5), then type FLASH when prompted.

macOS/Linux: run python3 -m pip install "esptool>=5,<6". Find the serial port such as /dev/cu.usbmodemXXXX, /dev/ttyACM0 or /dev/ttyUSB0. Hold BOOT, tap RESET, then release BOOT. Run python3 install_usb.py --port /dev/ttyACM0, then type FLASH.

## Safe preview

Run install_usb.py --port COM5 --dry-run (use python3 on macOS/Linux) to verify hashes and display the command without flashing.

If any file/hash/target/offset/NVS safety check fails, stop. Do not bypass checks or guess offsets.

After flashing, let the board reboot and verify OLED, Wi-Fi/Web Admin and firmware version. If it fails to start, capture serial logs before another attempt. Package creation is not proof of a physical USB test.
