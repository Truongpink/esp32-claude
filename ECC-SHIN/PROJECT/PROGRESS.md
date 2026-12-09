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


## Long-term memory MCP integration and Web Admin manager — source implementation

- Added memory.remember and memory.search as board-registered XiaoZhi MCP tools. The model can store explicit durable memories and search them before answering questions about saved dates, events, facts, and preferences.
- Added the event record kind and optional source/created_at/updated_at metadata while retaining schema version 1 and reading legacy records without those fields.
- Added LongTermMemory::Search and in-RAM last-recall telemetry; recall status does not write to flash.
- Added same-origin protected POST /api/memory for manual upsert/delete and GET /api/memory for listing records and recall status.
- Added an iPhone-oriented Web Admin memory panel with add/edit/delete, source and timestamp display, and refresh while the panel is open.
- Added host-test cases for event records, metadata preservation and legacy schema-1 records. Tests were added but not executed in this environment.
- Source-level review confirmed eight changed files, main only, and no OTA handler, partition-table, OTA upload or flash-write code changes. Web Admin handler capacity was raised from 20 to 22 to accommodate the two memory methods.
- GitHub Actions, firmware build, flash, OTA and on-device AI tool-call behavior: NOT TESTED. The model's decision to invoke MCP tools and successful real conversation recall must be verified after the user runs the workflow and installs the firmware.


## Long-term memory — Gemini Live function calling and recall correction

- Root cause VERIFIED from the pinned build source: the board had registered memory MCP tools, but the active protocol selected by the build overlay is GeminiLiveProtocol. That protocol previously sent no memory function declarations in setup and ignored incoming `toolCall` messages. The MCP tools therefore were not available to the active Gemini Live session.
- IMPLEMENTED: Gemini Live setup now declares `remember_memory` and `search_memory`, appends explicit memory-use rules to the configured system instruction, handles incoming function calls, executes the persistent memory operations, and sends matching `toolResponse.functionResponses` back to Gemini.
- IMPLEMENTED: a simplified `LongTermMemory::Remember(value)` generates a deterministic key; the store also detects normalized-equivalent conversation content and reuses an existing record instead of creating a duplicate.
- IMPLEMENTED: the shared store searches Vietnamese with/without diacritics, natural dates (1 tháng 2), numeric dates (01/02), and month-only questions (đầu tháng 2). Search returns up to eight matching records.
- IMPLEMENTED: Web Admin memory UI removes the key and kind fields, displays only saved content plus source/time metadata, and keeps edit/delete. Follow-up source correction sets the dock grid to six columns (the later CSS override had only five for six links), and preserves each record's internal kind when editing without exposing it in the UI.
- Root cause VERIFIED for the repeated LittleFS status message in Web Admin: the prior 1.5-second status timer also called `loadMemories()` while the memory tab was open, repeatedly replacing the panel status and reading the record list. IMPLEMENTED: removed memory polling from that timer; the list loads on tab entry, after a write/delete, or explicit refresh. This source finding concerns Web Admin status text; whether the device also spoke that phrase through TTS is NOT TESTED.
- Host test cases added for Vietnamese date and text search. Tests NOT RUN. Build, Actions, firmware installation, real Gemini function-call behavior and reboot recall NOT TESTED.
- No partition, Littlefs format/migration, OTA handler, OTA upload UI, partition table, or flash write path was changed.
