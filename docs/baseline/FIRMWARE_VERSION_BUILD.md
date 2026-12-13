# Firmware Version and Build

## Current build evidence — 2026-12-13

- Workflow: `.github/workflows/build-firmware.yml` (manual `workflow_dispatch`).
- Latest successful run: #144, run ID `49070551901`.
- Run source commit: `4db5ef7d032d73bd7d1adfe269ffedead7d78dd6`.
- Version reservation commit: `4aac988fc1cf2c4474ff6ba4a9e49f11791b7595` (parent is the run source commit; only `firmware-version.txt` changes from 105 to 106).
- Reserved firmware version: `106`.
- Build: ESP-IDF v6.1, ESP32-S3; all build, packaging, artifact-upload and Release-publish steps succeeded.
- Actions artifact: `chatai-tpios-106`, 2,893,770 bytes; SHA-256 `0df0760573a0269fbc6785e2a4094adb2b5b964269add4d9e25f8b99c98eba3e`.
- Release: [ChatAI TPIOS 106](https://github.com/Truongpink/esp32-claude/releases/tag/chatai-tpios-106).
- Release asset: `chatai-tpios-106.zip`, 2,893,754 bytes; contains exactly one application-only BIN, `chatai-tpios-106.bin`.

## Why the device can still report firmware 102

The device's Web Admin status supplied on 2026-12-13 reports firmware `102`, file `chatai-tpios-102.bin`, running partition `ota_1`, and OTA status valid. That is the firmware currently running on the board; it is not changed when a GitHub Actions build or Release is published.

Firmware 102 corresponds to successful workflow run #140 (run ID `48994349913`), whose source commit was `6c31b4e4ff63a75ce01a285c83a2ddafb212b519`. Firmware 106 was built later by run #144 from `4db5ef7d032d73bd7d1adfe269ffedead7d78dd6`. Therefore the board is still running the older 102 image and has not yet booted the 106 image.

The 102 source already contained an earlier flip-clock implementation, but it predates later OLED geometry and monochrome-rendering corrections. The 106 source includes the current corrected patch. A successful build or published Release does not install itself on the ESP32.

## Version source and build contract

- `firmware-version.txt` stores the last reserved integer. It is currently `106`.
- Workflow reserves the next integer before building and commits that reservation to `main`.
- The same reserved value is passed as `CHATAI_FIRMWARE_VERSION` to ESP-IDF.
- `scripts/apply_upstream_patches.py` sets the pinned upstream root `PROJECT_VER` from that value. This controls `esp_app_desc->version`.
- The main component receives the same compile definition for Web Admin's `firmware_version` and `firmware_file` fields.
- The workflow names the BIN, Actions artifact and Release using the same reserved value.

A failed build can leave the counter incremented because the version is reserved first. This is intentional and must not be interpreted as a successfully built or installed release.

## Version terminology

- Git commit SHA identifies source.
- Firmware version identifies build/application metadata.
- Artifact and Release identify downloadable packages.
- Device Web Admin JSON identifies the firmware actually running and its active partition.
These values are related but not interchangeable. Record all four when validating a release.

## Manual OTA verification

1. Download the ZIP from the Release link above; it contains exactly one application-only BIN.
2. Upload the ZIP through the device Web Admin OTA page (the page extracts the BIN in the browser).
3. Wait for the device to reboot and reconnect.
4. Re-open Web Admin and verify firmware `106`, file `chatai-tpios-106.bin`, and the new running OTA partition.
5. Treat the upgrade as complete only after the device reports 106 after reboot. A successful upload response alone is not proof that the new image booted.
