# Bluetooth / BLE Baseline

## Current implementation in the ChatAI TPIOS overlay

- BLE is implemented in firmware/board/chatai-tpios/bluetooth_manager.cc using ESP-IDF NimBLE.
- NimBLE is initialized lazily only after the user explicitly presses Bắt đầu quét; there is no boot-time or background scan.
- Scan mode is active so the device can receive Scan Response names, with duplicate reports merged by address in firmware. The radio window is low duty cycle (10 ms per 60 ms interval), duration is capped at 6 seconds, and the fixed result list is limited to 20 devices.
- The device list is static and bounded. HTTP handlers copy at most 20 small records; they do not allocate a large local device array on the HTTP server stack.
- The Web Admin Wi-Fi and BLE panels share the existing Wi-Fi navigation tab. In station mode, Wi-Fi controls use the new station APIs while BLE controls use the station Web Admin routes. In AP provisioning mode, the existing Wi-Fi controls and `/scan`, `/submit`, `/exit` handlers remain unchanged; the BLE panel stays hidden because the AP server does not expose the station-mode BLE API.
- Station-mode routes: GET /api/bluetooth/status, GET /api/bluetooth/devices, POST /api/bluetooth/scan/start, and POST /api/bluetooth/scan/stop.
- BLE start/stop and station Wi-Fi save require a browser Origin that exactly matches Host and is allowlisted as the current device IP, `chatai.local`, or `chatai-tpios.local`. This is a same-origin browser CSRF check, not user authentication; there is no custom X-ChatAI-CSRF token.
- BLE start, station Wi-Fi scan/save and OTA admission use the existing `ota_mutex`; Wi-Fi scans are rejected while BLE is scanning, and BLE start is rejected while XiaoZhi/Gemini audio is busy. OTA is rejected with HTTP 409 while BLE scanning is pending or active. No OTA partition, write, validation, or boot-selection logic is changed.
- StopScan keeps the scan state active until NimBLE reports `BLE_GAP_EVENT_DISC_COMPLETE`, preventing a new scan from racing the cancellation callback.
- The station Web Admin stops an active scan when its HTTP server is stopped.

## Wi-Fi protection

- The pinned `esp-wifi-connect` component is patched by `scripts/patch_wifi_portal.py` after dependency installation. Its manual station scan consumes its own `WIFI_EVENT_SCAN_DONE` event and skips `WifiStation::HandleScanResult()`, preserving the existing reconnect queue. The existing AP provisioning handlers and retry behavior are unchanged.
- Station-mode Wi-Fi endpoints are `POST /api/wifi/scan` and `POST /api/wifi/config`; the latter stores credentials through the existing `SsidManager` and restarts station mode after acknowledging the browser. The station-specific candidate-save helper preserves the previous password even when the SSID is unchanged, so a mistyped replacement can fall back to the prior credential.
- patch_wifi_portal.py still copies the same HTML asset into the existing AP portal. The new BLE block is feature-detected and remains hidden there because the AP portal has no /api/bluetooth/status route.
- ESP-IDF software coexistence is enabled. BLE controller and NimBLE host are pinned to core 1 while the existing Wi-Fi task affinity is left unchanged. This separates radio-stack CPU work from the Wi-Fi task, but may compete with audio/application tasks on core 1.
- ESP32-S3 shares one 2.4 GHz RF resource between Wi-Fi and BLE. Even with coexistence and a short low-duty scan, temporary Wi-Fi airtime/latency changes remain possible and require testing on the actual board.

## Historical failure and verification

Earlier standalone BLE code had a reported Origin/Host or CSRF validation failed, Load failed, and device instability. That standalone module is not the current build source and is not restored.
The updated overlay and post-dependency Wi-Fi component patch have not been built or tested on the physical ESP32-S3. Source-level checks do not establish that BLE is stable or that station Wi-Fi scan/save works on hardware; a successful compile and controlled device test are still required.

## Safe test sequence

1. Build manually through the existing GitHub Actions workflow; do not flash until the build succeeds.
2. Install only through the user's normal OTA procedure.
3. Confirm Wi-Fi reconnects and Web Admin remains reachable before scanning.
4. Open the Wi-Fi tab, run one BLE scan, and confirm the scan ends within 6 seconds.
5. Repeat three scans with a pause between them; check heap, reset reason, and Wi-Fi stability.
6. Verify OTA is rejected while scanning and works normally after scanning ends.
