# ChatAI TPIOS — Architecture Memory

## Repository-documented architecture
- Target: ESP32-S3; standalone ESP-IDF project at `firmware/standalone`.
- README describes firmware-owned Wi-Fi, audio I/O, OLED, local Web Admin, NVS settings and direct Gemini Live WSS/TLS connection.
- README describes mono PCM16 microphone input at 16 kHz and speaker output at 24 kHz.
- Web Admin is local and handles Gemini API key entry/replacement/deletion.
- Display documented as SSD1306 128×64 at I²C address 0x3C.

## Backend-service boundary — project-wide invariant

- The project has no standalone Backend application/service and must not add one. No project-owned cloud/VPS API server, relay/proxy, container or external service process may become a runtime/build dependency.
- Firmware-owned behavior (including Wake Word normalization/validation, NVS persistence, memory and device control) executes on the ESP32.
- web_admin_server.cc runs ESP-IDF's HTTP server on the ESP32 and serves local Web Admin/API routes. It is not an independent Backend service; removing it would break local device administration and existing APIs.
- Gemini Live WSS and Google Models API are direct ESP32-to-Google provider connections, not an intermediary Backend. The XiaoZhi cloud firmware/Assets update checks are disabled by the current build overlay and must remain disabled.
- Current source audit: no separately deployable Backend service project was found in the main repository tree. Source inspection only; no build or device test was run for this audit.

## Security and deployment boundaries
- README states local Web Admin uses HTTP and NVS encryption is not enabled; restrict access to trusted local networks.
- README documents application-only OTA against a 16 MB dual-slot layout. The physical board's installed partition table has not been independently read back.
- Do not expose Web Admin publicly or log API keys.

## Verification limits
The above is repository documentation evidence, not proof of runtime behavior. Confirm current source before modifying architecture.

## Gemini Live + LongTermMemory — user-reported runtime checkpoint (2026-12-09)
- Current build source selects `GeminiLiveProtocol` through the build overlay. Gemini Live exposes `remember_memory` and `search_memory` function declarations, handles incoming `toolCall` messages, and returns matching `toolResponse.functionResponses`.
- The setup correction is recorded in commit `d3831919752f52e22e82dbf57f60aa261c3e2473`: remove the unsupported `toolConfig.functionCallingConfig` object while preserving the memory function-calling path.
- **USER-REPORTED:** after installing the corrected firmware, Gemini Live connects and runs, and saved long-term memories can be recalled correctly in follow-up questions. The user describes overall operation as fairly stable.
- This is user-reported hardware behavior, not independently reproduced by the assistant. It confirms the basic connection/save/recall path exercised by the user, not exhaustive or long-duration testing.
- Host tests remain NOT TESTED in this environment. Microphone/speaker measurements, stress testing, exhaustive reboot persistence, and physical partition-table readback remain NOT TESTED unless separately evidenced.
- Treat Gemini Live setup and LongTermMemory integration as a working baseline; preserve the current tool declarations, `BLOCKING` behavior, tool-call/response flow, and persistent store during unrelated work.

## MultiNet6 Wake Word and logical Assets A/B (2026-12-10)
- ESP-SR model: English MultiNet6 `mn6_en`, selected through the pinned XiaoZhi/ESP-SR configuration. The build script packages the model and its required companion files into `srmodels.bin`.
- Wake phrase index records: `Hi Lily`, `Hey Lily`, `Hello Lily`, `Lily`. Runtime phrase enable flags are stored in NVS namespace `wake_word`; changes take effect after reboot.
- Physical partition table remains unchanged. The existing `assets` partition is 8 MiB at the current board layout; logical slot A is offset 0 / 4 MiB and slot B is offset 4 MiB / 4 MiB.
- Active logical slot is stored in NVS namespace `assets_ab`, key `active` (0=A, 1=B). If selected slot checksum validation fails, firmware falls back to the other valid slot.
- Dedicated Web Admin `POST /api/assets` streams the BIN into the inactive slot, validates the packed 12-byte header, payload checksum, `ZZ` asset entries, `index.json`, ESP-SR model table containing `mn6_en`, and four wake phrases, then changes the NVS active slot and restarts.
- The legacy in-place XiaoZhi Assets downloader is disabled to prevent erasing the active slot.
- GitHub Release publishes a separate `chatai-tpios-assets-<version>.bin`; the application-only OTA ZIP remains one BIN and is unchanged in content.
- LongTermMemory partition `memory` at `0x720000`, size `896 KiB`, and OTA partition layout are not modified.
- Source design only. Hardware wake accuracy, flash upload under interruption, fallback behavior and full build remain NOT TESTED until the user runs the workflow and tests the device.
