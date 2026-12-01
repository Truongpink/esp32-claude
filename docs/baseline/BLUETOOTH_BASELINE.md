# Bluetooth / BLE Baseline

## Current status

BLE scan code and API were added in prior commits, but the user reported that after Bluetooth scanning was introduced the ESP became unstable. This feature is not accepted as stable.

## Previously recorded implementation

- Passive scan design, approximately 10 seconds.
- Maximum device list around 32 entries.
- Intended routes include scan start/stop, status and discovered devices under `/api/bluetooth/`.
- Prior source commits include `55e90b62e4457b41aeb0a24b8a7147e23dc47f85` and `6d00dfd427804fede08c002aa2739eea61bde35a`.

## Known observed failure

User reported `POST /api/bluetooth/scan/start` was received but rejected with:
`DENIED Origin/Host or CSRF validation failed`.
The Web Admin showed “Load failed”. User also reported ESP instability/reboot or interruption after BLE scan addition.

## Verification status

SOURCE IMPLEMENTED / NOT STABLE ON DEVICE. No current evidence establishes BLE scan reliability or safe coexistence with Wi-Fi, HTTP admin, Gemini audio, PSRAM or OTA.

## Safety rule

Do not enable automatic scanning or run BLE scan concurrently with OTA. Before changing this area, inspect HTTP origin validation, scan lifecycle, task stack/priority, heap/PSRAM use, controller coexistence and cleanup. Prefer a bounded passive scan with explicit start/stop and OTA exclusion. Do not claim that an iPhone browser scan causes the ESP32 itself to scan; the Web Admin request controls the ESP32 BLE controller when the endpoint is implemented that way.
