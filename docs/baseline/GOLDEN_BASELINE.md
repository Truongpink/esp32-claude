# ChatAI TPIOS — Golden Baseline

**Baseline recorded:** 2026-12-01  
**Repository:** `Truongpink/esp32-claude`  
**Branch:** `main`  
**Repository HEAD at audit:** `3424758914a813127acbfadd0893cb4461343398`  
**Firmware source commit built:** `57db02071583a2410234a2c9ea735d9d13fd6740`  
**Firmware version reserved and built:** `15`  
**Upstream XiaoZhi:** `4de00aed740595a8713b01f8332b9b2cf30685bc` (v2.6.0)

## Why HEAD and firmware source commit differ

The successful manual workflow run #53 (run ID `46613235905`) was dispatched against source commit `57db020...`. Its first workflow step reserved version 15 by committing `firmware-version.txt`, producing repository HEAD `3424758914...`. The build then compiled the checked-out source revision `57db020...` with version 15. Therefore:
- `3424758914...` is the documentation audit's repository HEAD.
- `57db020...` is the source revision compiled into firmware 15.
- The automatic version-reservation commit is metadata, not a firmware code change.
- The user reports the current commit/firmware is running. This is accepted as user confirmation, but does not replace per-feature evidence below.

## Verification vocabulary

- **VERIFIED ON DEVICE** — user explicitly confirmed the behavior on the physical ESP32.
- **BUILD VERIFIED** — GitHub Actions completed the build/package successfully; physical behavior is not implied.
- **SOURCE IMPLEMENTED / NOT DEVICE VERIFIED** — implementation exists in repository but no sufficiently specific physical test is recorded.
- **KNOWN ISSUE** — defect, instability, or unresolved uncertainty is recorded.

## Current release evidence

| Item | Evidence | Status |
|---|---|---|
| Firmware 15 build | Actions run #53, success; ESP-IDF 6.1 | BUILD VERIFIED |
| Artifact | `chatai-tpios-15`, 2,473,176 bytes, SHA-256 `3a07a0273d79b4ebaef24fa2b648d7a18f780c9726bfdcec0504b0dd8e2f3c16` | BUILD VERIFIED |
| Release ZIP | Workflow step succeeded; one application BIN | BUILD VERIFIED |
| Device runtime | User stated current commit runs OK | User-confirmed general baseline; exact per-feature scope must remain explicit |
| OTA on physical board | Prior user reports successful OTA on earlier versions; no serial readback tied to v15 in this audit | Historical device evidence; v15 OTA confirmation not independently proven here |

## Golden principles

1. Preserve Wi-Fi provisioning, station connectivity, Web Admin, OTA, version reporting, Gemini Live, and the existing XiaoZhi audio path.
2. OTA integrity and recovery outrank feature additions.
3. Never equate source presence, successful compilation, upload completion, and a successful device boot.
4. Keep upstream pinned and apply deterministic patches only during workflow preparation.
5. Never change partition layout, NVS schema, or audio architecture casually.
6. Keep battery telemetry paused unless an existing board signal is proven; do not add hardware.
7. BLE scan remains a risk area; do not claim stable coexistence until verified.

## Documents in this baseline

- [Verified features](VERIFIED_FEATURES.md)
- [Hardware](HARDWARE_BASELINE.md)
- [Firmware architecture](FIRMWARE_ARCHITECTURE.md)
- [Wi-Fi and Web Admin](WIFI_WEB_ADMIN_BASELINE.md)
- [OTA](OTA_BASELINE.md)
- [Firmware version and build](FIRMWARE_VERSION_BUILD.md)
- [Gemini Live](GEMINI_LIVE_BASELINE.md)
- [XiaoZhi](XIAOZHI_BASELINE.md)
- [OLED UI](OLED_UI_BASELINE.md)
- [Bluetooth](BLUETOOTH_BASELINE.md)
- [Known issues](KNOWN_ISSUES.md)
- [Change control](CHANGE_CONTROL.md)
- [History](BASELINE_HISTORY.md)

Existing design references remain useful: `docs/GEMINI_AUDIO_DESIGN.md`, `docs/GEMINI_LIVE_WIRE_PROTOCOL.md`, `docs/GEMINI_BASELINE_COMPARISON.md`, `docs/OTA_FIRST_POLICY.md`, `docs/OTA_WEB_UPLOAD.md`, `docs/WEB_ADMIN.md`, and `docs/HARDWARE.md`.
