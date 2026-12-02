# Bluetooth / BLE Baseline

## Current implementation in the ChatAI TPIOS overlay

- BLE is implemented in firmware/board/chatai-tpios/bluetooth_manager.cc using ESP-IDF NimBLE.
- NimBLE is initialized lazily only after the user explicitly presses Bắt đầu quét; there is no boot-time or background scan.
- Scan mode is passive, duplicate-filtered, low duty cycle (10 ms window per 60 ms interval), with a 6-second duration and a fixed 20-device result cap.
- The device list is static and bounded. HTTP handlers copy at most 20 small records; they do not allocate a large local device array on the HTTP server stack.
- The Web Admin BLE panel is placed inside the existing Wi-Fi navigation tab. In station mode, the tab shows BLE controls while the AP provisioning controls remain hidden. In AP provisioning mode, the existing Wi-Fi controls and /scan, /submit, /exit handlers remain unchanged; the BLE panel stays hidden because that AP server does not expose the station-mode BLE API.
- Station-mode routes: GET /api/bluetooth/status, GET /api/bluetooth/devices, POST /api/bluetooth/scan/start, and POST /api/bluetooth/scan/stop.
- Mutating BLE routes use the existing IsSameOrigin() policy. The current station-mode server does not implement an X-ChatAI-CSRF token; no security check is removed or bypassed by this change.
- BLE start and OTA are serialized through the existing ota_mutex; OTA is rejected with HTTP 409 while a BLE scan is pending or active. No OTA partition, write, validation, or boot-selection logic is changed.
- The station Web Admin stops an active scan when its HTTP server is stopped.

## Wi-Fi protection

- No Wi-Fi manager, station, provisioning handler, SSID/password storage, connection retry, or AP-mode endpoint source is modified.
- patch_wifi_portal.py still copies the same HTML asset into the existing AP portal. The new BLE block is feature-detected and remains hidden there because the AP portal has no /api/bluetooth/status route.
- ESP-IDF software coexistence is enabled. BLE controller and NimBLE host are pinned to core 1 while the existing Wi-Fi task affinity is left unchanged. This separates radio-stack CPU work from the Wi-Fi task, but may compete with audio/application tasks on core 1.
- ESP32-S3 shares one 2.4 GHz RF resource between Wi-Fi and BLE. Even with coexistence and a short low-duty scan, temporary Wi-Fi airtime/latency changes remain possible and require testing on the actual board.

## Historical failure and verification

Earlier standalone BLE code had a reported Origin/Host or CSRF validation failed, Load failed, and device instability. That standalone module is not the current build source and is not restored.
The new overlay source has not been built or tested on the physical ESP32-S3 in this change. A successful compile and controlled device test are still required before considering BLE stable.

## Safe test sequence

1. Build manually through the existing GitHub Actions workflow; do not flash until the build succeeds.
2. Install only through the user's normal OTA procedure.
3. Confirm Wi-Fi reconnects and Web Admin remains reachable before scanning.
4. Open the Wi-Fi tab, run one BLE scan, and confirm the scan ends within 6 seconds.
5. Repeat three scans with a pause between them; check heap, reset reason, and Wi-Fi stability.
6. Verify OTA is rejected while scanning and works normally after scanning ends.
