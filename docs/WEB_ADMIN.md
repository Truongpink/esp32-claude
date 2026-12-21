# Local Web Admin

The device has two distinct local web entry points, depending on its Wi-Fi mode:

- **Wi-Fi setup (AP mode):** hold BOOT for 2 seconds after startup. Connect the phone to `ChatAI-TPIOS-<suffix>` and open `http://192.168.4.1/`. The ChatAI page uses the existing provisioning endpoints to scan networks, test credentials, save them and exit setup mode.
- **Device administration (station mode):** after the ESP32 joins home Wi-Fi, open `http://<device-ip>/` or the same-origin device `.local` hostname from a device on the same LAN. The station-mode Web Admin exposes status, Gemini settings, long-term memory management and firmware OTA.

The AP-mode Wi-Fi provisioning server and station-mode Web Admin are separate HTTP server instances. OTA is exposed only by the station-mode Web Admin. This prevents firmware writes while the device is in initial provisioning mode.

## Station-mode endpoints

- `GET /api/status` reports IP, SSID, Gemini enabled state and whether an API key is configured. It never returns the key. It also reports uptime, free/minimum heap, largest heap block, free/largest PSRAM block, reset-reason code, chip core/revision and speaker volume. These are live read-only diagnostics, not proof of microphone or BLE health.
- `GET /api/config` returns model and system prompt, but not the API key.
- `POST /api/config` stores Gemini settings in NVS. A blank API-key field preserves the previously saved key.
- `POST /api/config` also accepts `clear_api_key: true` to explicitly erase the saved key; the browser asks for confirmation. The key is never returned.
- `POST /api/audio` validates and stores speaker volume (0–100) and microphone sensitivity level (1–10, default 5) in the audio codec's NVS namespace.
- `POST /api/gemini/wake` reuses the physical BOOT-button state transition to open the configured Gemini Live session; it does not create a separate session.
- `GET /api/gemini/chat` returns the current boot's bounded chat history and whether the Gemini Live session is ready.
- `POST /api/gemini/chat` sends a UTF-8 text turn (maximum 1,024 bytes) to the active Gemini Live session. Both chat endpoints are same-origin Web Admin routes; chat history is held in RAM only (up to 20 messages) and is cleared on reboot.
- `POST /api/ota` accepts a raw application-only ESP-IDF BIN and streams it to the inactive OTA partition.

The OTA UI accepts both `.bin` and `.zip`. ZIP extraction happens in the browser; only the extracted application BIN is sent to the ESP32. Do not upload the merged USB-FLASH BIN. See [OTA_WEB_UPLOAD.md](OTA_WEB_UPLOAD.md) for artifact naming, validation and partition details.

The server accepts same-origin requests using the device IP or a matching `.local` hostname. There is intentionally no PIN or login. Origin checking reduces cross-origin browser abuse but is not authentication. The server uses plain HTTP, so use only a trusted private Wi-Fi network and never expose port 80 to the public Internet.

## Diagnostics limitations

The diagnostics values are read-only snapshots. `reset_reason` is the ESP-IDF numeric reset reason; it is not a crash backtrace. PSRAM fields report allocator availability and may be zero when PSRAM is unavailable. Battery percentage is intentionally not reported because the current two-wire power arrangement has no verified battery telemetry path. The microphone control adjusts digital PCM gain only; it cannot correct uncertain microphone wiring or analog front-end limitations.

The audio controls use the existing I2S codec and add no hardware. Microphone sensitivity is a bounded level from 1–10, with level 5 mapped to unity gain; lower levels attenuate and higher levels amplify. PCM16 saturation is applied, so higher levels can amplify noise or clip loud input. Device behavior still requires validation on the physical board.

## LongTermMemory diagnostics

The station-mode `GET /api/status` response also exposes the current boot's LongTermMemory diagnostics: RAM and LittleFS pass/total counts, reboot-persistence state, overall result, bounded failure names, and the uptime when the run completed. The Overview page displays these values on iPhone and refreshes them through the existing status polling. Results are held in RAM for the current boot; diagnostics already run once during board initialization when LittleFS mounts. The reboot-persistence fixture uses isolated `.diag_*` files and does not touch `/memory/records.json`. There is deliberately no manual rerun button, avoiding repeated flash writes; the existing boot-time test performs its persistence check on the next reboot.


## Long-term memory

The **Bộ nhớ dài hạn** tab lists saved content and its source/time metadata. Users can add, edit, delete and manually refresh records. The editor does not expose internal record keys or record kinds. The panel loads records when opened and after a write/delete; it does not poll the LittleFS record file on the 1.5-second device-status timer. AI retrieval status is updated when the user refreshes or reopens the panel.
