# Wi-Fi and Web Admin Baseline

## Two separate web entry points

### Provisioning / AP mode
- Existing XiaoZhi Wi-Fi provisioning server is patched by `scripts/patch_wifi_portal.py`.
- Project documentation records holding BOOT for 2 seconds after startup to reopen Wi-Fi setup.
- Connect to the device setup AP and open `http://192.168.4.1/`.
- The page uses existing provisioning endpoints for scanning networks, testing credentials, saving credentials and leaving setup mode.

### Station-mode administration
- `WebAdminServer` runs as a separate HTTP server after station connection.
- Access by device IP or the configured mDNS name. The current source advertises `http://chatai.local`; `chatai-tpios.local` is accepted by the browser-origin allowlist for compatibility but is not advertised by the current mDNS setup.
- OTA is station-mode only.
- Station-mode Wi-Fi controls use `POST /api/wifi/scan` and `POST /api/wifi/config`; `POST /api/wifi/scan?probe=1` feature-detects the station API without starting a scan. Both routes require a same-origin browser request.
- The scan is available only while connected and idle. Its SCAN_DONE event is separated from the station manager's saved-network reconnect queue so a manual scan cannot trigger an unintended network switch.
- Saving a network writes it to the existing `wifi` NVS namespace through `SsidManager`, puts the new credential first, retains other saved networks and the previous password for the same SSID as fallback candidates, and schedules a station restart after the HTTP response.
- The AP provisioning routes `/scan`, `/submit`, and `/exit` remain unchanged.

## Current documented/API surface

| Route | Purpose | Notes |
|---|---|---|
| GET /api/status | IP, SSID, Gemini enabled/key-configured state, runtime diagnostics and firmware/partition metadata | API key must never be returned |
| POST /api/wifi/scan | Scan nearby 2.4 GHz access points while station mode is connected | Bounded result list; same-origin required; rejects while audio, BLE scan or firmware operation is active |
| POST /api/wifi/scan?probe=1 | Detect station-mode Wi-Fi API availability | Does not start a radio scan; same-origin required |
| POST /api/wifi/config | Save a new SSID/password and restart station connection | Same-origin browser request required; old saved networks remain fallback candidates |
| GET /api/config | Gemini model and system prompt/config | Secret excluded |
| POST /api/config | Save Gemini configuration to NVS | Blank key preserves stored key |
| GET /api/models | Discover eligible Gemini Live models | Requires saved API key; HTTPS Models API |
| POST /api/models/refresh | Refresh model cache | Must yield to OTA |
| POST /api/ota | Stream application-only BIN into inactive OTA partition | Never upload merged USB image |

The exact route implementation is in `firmware/board/chatai-tpios/web_admin_server.cc`; the embedded page is `web_admin.html`.

## Security boundary

- No PIN/login is implemented; intended only for a trusted private LAN.
- HTTP is plain text. Do not expose port 80 to the public Internet.
- Same-origin Host/Origin checks reduce cross-origin browser abuse but are not authentication.
- API keys are stored in NVS and not returned to the browser. A physically capable attacker may extract device storage.
- Never include API keys, tokens or full credential-bearing WebSocket URLs in logs.

## Verification

User has used local Web Admin and Wi-Fi setup in prior bring-up. The station-mode scan/save handlers and browser wiring are implemented in source, but have not been built or tested on the physical ESP32-S3. The AP provisioning handlers remain unchanged. BLE origin handling and scan lifecycle are documented in [Bluetooth baseline](BLUETOOTH_BASELINE.md).
