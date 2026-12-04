# ChatAI TPIOS — Progress

## ECC Shin integration
- Initial ECC Shin repository integration documentation added under `ECC-SHIN/`.
- Root `AGENTS.md` and `README.md` link to the ECC Shin governance and project memory.
- Firmware source was not in scope and was not intentionally modified by this integration.
- No build, GitHub Actions, flash, OTA or hardware test was run.

## Station Wi-Fi and BLE hardening — source implementation

- Added station-mode Web Admin Wi-Fi discovery at `POST /api/wifi/scan`, including a non-scanning capability probe, and network save at `POST /api/wifi/config`.
- The pinned `78/esp-wifi-connect` station component receives its manual-scan patch in `scripts/patch_wifi_portal.py`, after `idf.py reconfigure` installs managed components. Manual scan completion is isolated from the existing saved-network reconnect queue.
- Station network saves use the existing `SsidManager` NVS namespace through a station-specific candidate method; other saved networks and the previous password for the same SSID remain fallback candidates. A delayed station restart applies the new priority credential.
- BLE browser start/stop now use strict same-origin Origin/Host validation against the device IP and supported mDNS names. BLE start is rejected while XiaoZhi/Gemini audio is active.
- BLE cancellation no longer marks the scan finished before NimBLE reports discovery completion. Wi-Fi and BLE scan operations are serialized against each other and firmware operations.
- Web Admin JavaScript now selects AP provisioning endpoints in AP mode and station-mode APIs in normal Web Admin mode. Visual layout and OTA code paths were not changed.
- Source-level checks: Web Admin JavaScript syntax PASS; Web Admin route count 20/20; new station Wi-Fi routes and UI wiring present; no OTA handler/partition code intentionally changed.
- Build, GitHub Actions, flash, OTA and physical-device tests: NOT TESTED. Do not treat Wi-Fi scan/save or BLE stability as hardware-verified.

## Repository baseline observed during integration
- Default branch: `main`.
- Latest commit observed before integration: `b0b7218fbe67bdb176cbd58d06ce842856f172ca`.
- Current integration commit will supersede that baseline; verify branch HEAD after all writes.
- README documents ESP-IDF 6.1 and ESP32-S3 standalone firmware.

## Next work
1. Verify every added/updated file on GitHub and inspect the resulting commit diff.
2. Keep architecture and status memory synchronized with future source-level findings.
3. Validate firmware claims only when an explicitly authorized build/device test is performed.
