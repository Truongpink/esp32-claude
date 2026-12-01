# Wi-Fi and Web Admin Baseline

## Two separate web entry points

### Provisioning / AP mode
- Existing XiaoZhi Wi-Fi provisioning server is patched by `scripts/patch_wifi_portal.py`.
- Project documentation records holding BOOT for 2 seconds after startup to reopen Wi-Fi setup.
- Connect to the device setup AP and open `http://192.168.4.1/`.
- The page uses existing provisioning endpoints for scanning networks, testing credentials, saving credentials and leaving setup mode.

### Station-mode administration
- `WebAdminServer` runs as a separate HTTP server after station connection.
- Access by device IP or the configured mDNS name. README currently documents `http://chatai.local`; older project notes used `chatai-tpios.local`. Verify the actual advertised hostname in the current runtime before standardizing client instructions.
- OTA is station-mode only.

## Current documented/API surface

| Route | Purpose | Notes |
|---|---|---|
| GET /api/status | IP, SSID, Gemini enabled/key-configured state, runtime diagnostics and firmware/partition metadata | API key must never be returned |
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

User has used local Web Admin and Wi-Fi setup in prior bring-up. Source and CI evidence do not guarantee every route or browser behavior is stable. Bluetooth scan endpoint has a known origin/CSRF denial report; see [Bluetooth baseline](BLUETOOTH_BASELINE.md).
