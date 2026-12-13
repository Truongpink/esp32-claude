# Firmware Version and Build

## Workflow #144 and firmware 106 — artifact inspection

- Workflow: `.github/workflows/build-firmware.yml`, manual `workflow_dispatch`.
- Run #144, ID `49070551901`, completed successfully.
- Checked-out source commit: `4db5ef7d032d73bd7d1adfe269ffedead7d78dd6`.
- Reservation commit: `4aac988fc1cf2c4474ff6ba4a9e49f11791b7595`; it changes `firmware-version.txt` from 105 to 106 and has the source commit as its parent.
- Build job: `150942875842`; all checkout, version reservation, source preparation, cache, ESP-IDF build, packaging, artifact upload and Release publication steps completed successfully.
- ESP-IDF: v6.1; target: ESP32-S3.
- Actions artifact: `chatai-tpios-106`; artifact archive 2,893,770 bytes; API digest `sha256:0df0760573a0269fbc6785e2a4094adb2b5b964269add4d9e25f8b99c98eba3e`.
- Extracted artifact contents: exactly one file, `chatai-tpios-106.bin`, 2,893,616 bytes.
- Extracted BIN SHA-256: `18495a1ce60f1d97d02b99e706e8d101321765f21a8beae709ce422b2cad5e1f`.
- ESP-IDF application descriptor parsed from the BIN at offset `0x20`: version `106`, project `xiaozhi`, ESP-IDF `v6.1`.
- Release ZIP: `chatai-tpios-106.zip`, 2,893,754 bytes; Release asset digest `sha256:aa0b39439704d061d4d8b154b86a0df166e750a022a64b8a3ed631f6b8201b24`.
- Release: https://github.com/Truongpink/esp32-claude/releases/tag/chatai-tpios-106

## What the binary inspection proves

The extracted application BIN contains strings uniquely associated with the current ChatAI overlay, including `ICT-7`, `pool.ntp.org`, `SNTP initialized and started`, and `CHUA DONG BO GIO`. Together with the successful workflow source-preparation and build steps, this supports that the Vietnam timezone, SNTP patch and flip-clock update code were linked into firmware 106.

This is a binary-level presence check, not a full source-map/debug-symbol proof and not a physical OLED test. The binary is an ESP-IDF application image, not an ELF file with full source/debug metadata.

## Source preparation and cache review

- Workflow #144 checked out the source commit above.
- `scripts/prepare_upstream.py` pins XiaoZhi to `4de00aed740595a8713b01f8332b9b2cf30685bc` and calls `scripts/apply_upstream_patches.py` and `scripts/apply_assets_ab_patch.py` before compilation.
- The workflow's prepare step completed successfully.
- Managed-component cache key includes hashes of the prepare/patch scripts; the pinned upstream SHA is declared in `prepare_upstream.py`, so changing the pin also changes that script hash.
- Compiler cache uses ccache, which validates compiler flags and source content before reusing objects. The workflow creates a per-run cache key with a restore prefix; no specific stale-object defect was found in run #144.
- The version reservation occurs before build. The run source commit has `firmware-version.txt = 105`; the workflow increments and commits 106, then passes 106 into ESP-IDF and artifact naming.
- No workflow defect was found in run #144.

## Device installation status

The user has now confirmed that firmware 106 was installed on the ESP32. A fresh Web Admin JSON/screenshot after installation has not yet been independently inspected in this audit. Therefore installation is user-reported, while the artifact's embedded version 106 is independently verified from the downloaded BIN.

## Version terminology

- Git commit SHA identifies source.
- Firmware version identifies build/application metadata.
- Artifact and Release identify downloadable packages.
- Device Web Admin JSON identifies the firmware actually running and its active partition.
These values are related but not interchangeable. Record all four when validating a release.
