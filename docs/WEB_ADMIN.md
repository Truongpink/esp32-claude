# Local Web Admin

The device has two distinct local web entry points, depending on its Wi-Fi mode:

- **Wi-Fi setup (AP mode):** hold BOOT for 2 seconds after startup. Connect the phone to `ChatAI-TPIOS-<suffix>` and open `http://192.168.4.1/`. The ChatAI page uses the existing provisioning endpoints to scan networks, test credentials, save them and exit setup mode.
- **Device administration (station mode):** after the ESP32 joins home Wi-Fi, open `http://<device-ip>/` or the same-origin device `.local` hostname from a device on the same LAN. The station-mode Web Admin exposes status, Gemini settings and firmware OTA.

The AP-mode Wi-Fi provisioning server and station-mode Web Admin are separate HTTP server instances. OTA is exposed only by the station-mode Web Admin. This prevents firmware writes while the device is in initial provisioning mode.

## Station-mode endpoints

- `GET /api/status` reports IP, SSID, Gemini enabled state and whether an API key is configured. It never returns the key.
- `GET /api/config` returns model and system prompt, but not the API key.
- `POST /api/config` stores Gemini settings in NVS. A blank API-key field preserves the previously saved key.
- `POST /api/ota` accepts a raw application-only ESP-IDF BIN and streams it to the inactive OTA partition.

The OTA UI accepts both `.bin` and `.zip`. ZIP extraction happens in the browser; only the extracted application BIN is sent to the ESP32. Do not upload the merged USB-FLASH BIN. See [OTA_WEB_UPLOAD.md](OTA_WEB_UPLOAD.md) for artifact naming, validation and partition details.

The server accepts same-origin requests using the device IP or a matching `.local` hostname. There is intentionally no PIN or login. Origin checking reduces cross-origin browser abuse but is not authentication. The server uses plain HTTP, so use only a trusted private Wi-Fi network and never expose port 80 to the public Internet.
