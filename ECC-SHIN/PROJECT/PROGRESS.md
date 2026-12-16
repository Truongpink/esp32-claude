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

## Stable checkpoint — Gemini Live + LongTermMemory (2026-12-09)

### Current source baseline
- **Gemini Live setup correction:** commit `d3831919752f52e22e82dbf57f60aa261c3e2473` (`fix: remove unsupported Gemini Live toolConfig`).
- **Current repository HEAD observed before this documentation update:** `2e745f45392bf04efcd684d3bed774c335556558` (`chore(release): reserve ChatAI TPIOS firmware 75`). This later release commit changes only `firmware-version.txt` from 74 to 75; it does not alter the Gemini or memory implementation.
- The code checkpoint above is the source baseline for the working Gemini Live + memory integration. Do not confuse the source fix commit with the later firmware-version reservation commit.

### Gemini Live connection failure and minimal correction
- **VERIFIED — source diagnosis:** Gemini Live setup failed before `setupComplete` with the Web Admin diagnostic `setup_failed` / `Gemini Live setup failed before setupComplete`.
- The setup payload included `toolConfig.functionCallingConfig.mode = "AUTO"`. That field was incompatible with the `BidiGenerateContentSetup` setup schema used by this implementation.
- **IMPLEMENTED — commit d383191:** removed only the three `toolConfig` construction lines from `firmware/protocols/gemini_live_protocol.cc`.
- Preserved the supported function declarations for `remember_memory` and `search_memory`, `BLOCKING` behavior, incoming `HandleToolCall` handling, and matching `toolResponse` response flow.
- The corrective commit changed one source file and did not intentionally alter WebSocket/TLS, API key handling, audio streaming, LittleFS storage, partition layout, Web Admin UI, or OTA paths.

### User-reported device result after installing the corrected firmware
- **USER-REPORTED:** Gemini Live now connects and runs normally.
- **USER-REPORTED:** LongTermMemory saves information and answers follow-up questions about saved information correctly.
- **USER-REPORTED:** Overall operation is currently “running fairly steadily” / “khá ổn”.
- These are successful real-device observations reported by the user. They are not independently reproduced or measured by the assistant; preserve the evidence label as USER-REPORTED.
- Earlier source-level host tests were added but were not run in this environment. Do not mark those tests as passed.
- This report updates the earlier “Gemini function-call behavior and recall NOT TESTED” status: the user has now exercised the integrated behavior on-device and reported success. It does not establish exhaustive edge-case, long-duration, reboot, or stress-test coverage.

### Regression-protection rules for follow-up work
- Treat Gemini Live setup and LongTermMemory function calling/recall as a working baseline.
- Do not casually modify the setup payload, function declarations, `BLOCKING` mode, `HandleToolCall`, or `toolResponse` flow.
- Do not replace or rewrite the persistent LittleFS store, change its schema/partition, format/erase it, or risk existing saved records without a specifically approved migration plan.
- Keep the current Web Admin memory editor behavior; do not expose the internal key/kind fields again unless explicitly requested.
- Any future change must be narrow, source-reviewed, and checked for regressions against connection, saving, recall, and existing records.
- No GitHub Actions, build, flash, or OTA was run as part of this documentation checkpoint. The user remains responsible for manually running the workflow and installing firmware unless separately authorizing those operations.


## Web Admin Gemini wake control — source implementation

- Added POST /api/gemini/wake for the iPhone Web Admin Gemini tab.
- The endpoint requires a same-origin browser request, rejects requests during OTA, requires Gemini enabled with an API key, and accepts commands only while the Application is in kDeviceStateIdle.
- The endpoint reuses Application::ToggleChatState(), the same event-driven path used by the physical BOOT click. Duplicate requests coalesce through the existing event-group bit; requests while Connecting/Listening/Speaking are rejected.
- /api/status now reports the current Application device state. The Gemini tab shows an explicit wake button, disables it unless the device is idle, and displays request errors/status.
- Route capacity increased from 22 to 23 only for the added endpoint. No OTA route, OTA handler, partition, flash write, or data partition was changed.
- Voice keyword wake is not implemented in this change. Source confirms the pinned XiaoZhi integration can load MultiNet from the assets partition, but the current project config defaults wake-word support to disabled and no packaged English MultiNet model or on-device asset inventory has been verified. Enabling Hi Lily / Hey Lily / Hello Lily requires confirming/providing an English MultiNet model in the existing assets partition and then wiring the persisted phrase list to CustomWakeWord; do not pretend the Web Admin list alone can recognize speech.
- Build, JavaScript runtime, GitHub Actions, firmware installation, and hardware wake-button behavior: NOT TESTED.

## 2026-12-10 — MultiNet read-only preflight

- Added read-only /api/status diagnostics for the assets partition descriptor and a 12-byte header read; no erase, write, mount, NVS mutation, or partition change is performed.
- Added runtime audio diagnostics: wake-engine availability, detector-running state, and the currently exposed wake-word list.
- Added a compact diagnostic readout in the Gemini tab, refreshed by the existing status poll.
- This is a preflight only: it does not enable MultiNet, alter index.json, update srmodels.bin, or claim that the assets checksum/model payload has been verified.
- Hardware result remains NOT TESTED until the user installs the firmware and checks the Gemini tab.

## 2026-12-10 — MultiNet6 and logical A/B Assets
- User approved English MultiNet6 wake detection and a safe Assets A/B updater.
- The existing physical 8 MiB `assets` partition and partition table are retained; two logical 4 MiB slots are used inside it for compatibility with application-only OTA.
- Build pipeline publishes a separate versioned Assets BIN; it is not included in the firmware OTA ZIP.
- Assets upload writes only the inactive slot, validates the packed image/checksum/model/phrases, then switches the active slot in NVS.
- Legacy in-place Assets download is disabled to prevent overwriting the active slot.
- Four wake phrases: Hi Lily, Hey Lily, Hello Lily, Lily. Phrase switches are stored in NVS and take effect after reboot.
- Hardware recognition and actual build remain untested until the user runs Actions and installs firmware/assets.

## 2026-12-10 — MultiNet6 / logical A-B Assets implementation checkpoint
- ECC Shin guide, core governance, security policy, project architecture/decisions, and research/development/testing/review skills read.
- User approved implementing MultiNet6 wake phrases and safe logical A/B Assets upload.
- Commits on `main`:
  - `0551a7dd5db7a9af440401e85ed0446ad9eb6651` — build pipeline and separate Assets release artifact.
  - `b017e89a670629713c404134272e4096a86618f1` — Assets A/B upload and Wake Word NVS APIs.
  - `0a6244482bfcd08f0013ef479973e5d09e6cccc1` — avoid checksum scanning on every status poll; guard legacy image overlap.
  - `855aa62b637908bbee429183877b562bfa3898b1` — Web Admin Lily controls and Assets uploader.
  - `4e6cf58c92ba3c3d3b0175242703fbcd413dda7e` — route capacity and diagnostic cleanup.
  - `2397fae1557507fd662723cb17cf3ef6862cc708` — protect fallback active slot.
  - `92882541c39fe8acc2d736d2acdeb0686d5feb25` — add required algorithm include to upstream patch script.
  - `fef1b6b4b44be9a0a947686a8a9f85d465ea6134` — protect legacy full-size Assets before A/B writes.
- Physical partition CSV, OTA handler/partition layout and LongTermMemory partition were not changed.
- HTML inline JavaScript syntax check: PASS.
- No GitHub Actions, build, flash, OTA or hardware test was run.
- Build/patch script execution, C++ compilation, model availability at build time and physical wake recognition remain NOT TESTED.

## 2026-12-10 — final source review additions
- `575b8ecaedeec9505305941c0bede71d680c28f0`: fixed packed Assets parsing to strip the upstream `ZZ` prefix and parse the ESP-SR model table for `mn6_en`.
- `b47b9bf0006621d2ca106073aa04c240a55e1d51`: legacy download URLs are ignored without blocking normal active-slot asset loading.
- `17caa7fe2481e8d25df56c6b312cf0abed66bc8d`: MultiNet does not process audio when all wake phrases are disabled.
- `d3957850805c34feef69b228fa80257ea66a940f`: added build-time Assets verifier; workflow now rejects malformed, oversized or missing-model Assets before release.
- ESP-SR model-table parser is based on the documented 32-byte model-name and 40-byte per-file descriptor layout in Espressif's model loader source.
- Still NOT TESTED: Python patch execution, verifier execution against a real generated BIN, ESP-IDF compile, build output size, runtime model load, upload interruption and microphone accuracy.

## 2026-12-10 — workflow #118 compile failure and correction
- GitHub Actions run #118 (run ID `48520873237`) was observed in progress and later completed with failure. It was dispatched on source commit `575b8ecaedeec9505305941c0bede71d680c28f0`; the assistant did not start or rerun it.
- Failure cause from job log: `scripts/apply_assets_ab_patch.py` generated `std::min(sizeof(buffer), payload_size - consumed)` with conflicting `unsigned int` and `size_t` argument types in `assets.cc`.
- Corrected by commit `5732550e461f0017a08d6ea0481e50e7f8007ee8`: explicit `std::min<size_t>` and size conversion.
- Additional review commits:
  - `8ea48ac0226380b9acbf76f996bf05f0cc0ab9bd` — ESP-SR metadata validation uses heap-backed buffer rather than an 8 KiB HTTP task stack array.
  - `dd03e450588bdf258fd08b0171a7b6cbd0f7bc14` — Assets upload/checksum I/O uses larger bounded chunks.
  - `f8fd4219ab121ada99d46fa8040aec842db202ca` — runtime diagnostics report detector stopped when no wake phrases remain enabled.
- Run #118 failed before artifact preparation; no firmware BIN, Assets BIN or Release was published by that run.
- Run #118 reserved firmware version 80 in `firmware-version.txt`; the next manual workflow dispatch will reserve the next version.
- The type mismatch is corrected in current `main`. No Actions/build/flash/OTA was started by the assistant. A new build is still required and must be started by the user.

 
## Assets BIN upload — stable device checkpoint (2026-12-10)
- Detailed investigation and lessons recorded in [docs/ASSETS_UPLOAD_TROUBLESHOOTING.md](../../docs/ASSETS_UPLOAD_TROUBLESHOOTING.md).
- Earlier fixes addressed pre-erasing the full inactive slot, HTTP receive timeout handling, duplicate preflight validation and browser/server progress confusion. They did not fully resolve the user's reported intermittent failure.
- Runtime evidence from a failed upload showed 4,058,859 request bytes, 1,346,400 received, 1,343,488 written, `errno=5 (EIO)`, `SO_ERROR=0`, zero HTTPD receive timeouts, and a 14,734 ms gap since the last successful receive. Heap and reported Wi-Fi RSSI were healthy. This did not prove the exact internal LWIP cause.
- Final architecture correction: commit `c315af0129182acb389b88dfcb33663c47a6f2dc` stages the complete request in PSRAM before Flash work, then copies each block to an internal-RAM buffer for `esp_partition_write()`. It changes only `firmware/board/chatai-tpios/web_admin_server.cc`.
- USER-REPORTED: after installing the updated firmware, the user reported the Assets flow now works and wake/activation also works ("Chạy ok đánh thức cũng được rồi"). This is a successful user device report, not an independently reproduced assistant test.
- Preserved: OTA handler/UI/partitions, physical partition table, logical 4 MiB A/B slots, active-slot NVS switch-after-validation, checksum/index/model/wake-phrase validation and LongTermMemory.
- Assistant did not run Actions, build, flash or OTA. Do not claim the precise original LWIP EIO origin was proven. Treat Assets upload as a stable checkpoint; stop speculative edits unless a concrete regression is reported.


## 2026-12-10 — Wake Word implementation workflow documented
- Added [docs/WAKE_WORD_IMPLEMENTATION.md](../../docs/WAKE_WORD_IMPLEMENTATION.md) as the end-to-end engineering record for voice-keyword wake, distinct from the earlier manual Gemini Web Admin/BOOT wake button.
- Verified from current source: pinned XiaoZhi revision `4de00aed740595a8713b01f8332b9b2cf30685bc`; ESP-SR English MultiNet6 model `mn6_en`; four Lily phrases; build-time phrase packaging; NVS phrase settings; AFE → CustomWakeWord → AudioService → Application event path; separate Assets BIN and logical A/B safety model.
- The document records the development sequence, initial not-implemented boundary, build failure/correction history, Assets upload lessons, deployment procedure and a future acceptance checklist.
- USER-REPORTED: after installing the firmware and successfully updating Assets, the user reported that wake/activation also worked. This is not an assistant-run hardware test or a measured accuracy/stability result.
- Documentation-only change. No firmware source, Web Admin UI, partition, OTA path, Actions, build, flash or OTA operation was changed or run.


## 2026-12-10 — Firmware-only default build workflow
- User approved recording the Assets build policy and simplifying the normal GitHub Actions workflow.
- Updated `.github/workflows/build-firmware.yml`: normal manual workflow now builds and publishes only the application firmware BIN/OTA ZIP.
- Removed the mandatory `generated_assets.bin` existence check, Assets image verifier invocation, Assets BIN copy/size check, Actions artifact upload and GitHub Release attachment.
- Kept the Assets A/B firmware/runtime code, patch script, Web Admin uploader and partition behavior intact. No Assets source or device storage code was deleted.
- Assets build is reintroduced only when model/phrase/index/speech payload or Assets format/layout/loader compatibility actually changes; ordinary firmware code changes reuse the installed Assets.
- Workflow and ECC documentation were edited only. Assistant did not run GitHub Actions, build, flash or OTA. The user remains responsible for starting the next workflow.


## 2026-12-11 — Dynamic Wake Word management and Web Admin cleanup

- **IMPLEMENTED:** Web Admin Wake Word manager now supports add/edit/enable/disable/delete for up to 16 English phrases. `POST /api/wake-word/config` stores `enabled` and a JSON `phrases` list in NVS namespace `wake_word`; legacy Lily keys remain synchronized for rollback compatibility.
- **IMPLEMENTED:** the pinned XiaoZhi `CustomWakeWord` overlay loads the NVS list at initialization and registers enabled phrases with the existing MultiNet6 model. If no custom list exists, the four packaged Lily phrases and legacy switches remain the fallback. Phrase changes take effect after reboot; no Speech Assets rebuild is required for list edits.
- **IMPLEMENTED:** Assets upload validation no longer requires the literal four Lily phrases. It still checks English MultiNet config, at least one valid wake command, packed image/checksum structure and the `mn6_en` model before A/B activation.
- **IMPLEMENTED:** redundant Gemini Live listening/speaking status card removed; manual Gemini wake control and runtime state handling remain. Speech Assets uploader moved from Gemini tab to OTA tab; `/api/assets` endpoint, upload client logic, inactive-slot write, validation and active-slot switch remain in place.
- **Source checks:** Web Admin JavaScript syntax PASS; no duplicate HTML IDs; all `$()` DOM references resolve; Assets panel is in OTA only; Gemini status card IDs removed. These are source-level checks only.
- **NOT TESTED:** firmware build, Actions, device OTA, reboot, custom phrase recognition quality, NVS persistence on hardware, Speech Assets upload or A/B failover. User must run the firmware-only workflow and install firmware; no Assets rebuild is needed for custom phrase list edits.


## 2026-12-11 — Compact custom Wake Word manager

- **IMPLEMENTED:** The four built-in Lily phrases (Hi Lily, Hey Lily, Hello Lily, Lily) are retained in the configuration payload but filtered out of the editable Web Admin list. Their existing enabled/disabled state is preserved when present; missing defaults are restored as enabled.
- **IMPLEMENTED:** Custom phrases are placed behind a collapsed-by-default summary row. Expanding reveals the custom list and existing add/edit/enable/disable/delete controls. The summary reports enabled custom phrases and total custom phrase count.
- **LIMIT:** Firmware-side Wake Word validation allows 16 phrases total. The UI therefore allows up to 12 custom phrases in addition to the four Lily defaults; no backend limits or validation were changed.
- **PRESERVED:** /api/wake-word/config, NVS format, MultiNet6 model/runtime, phrase validation, existing custom phrases, Gemini controls, Speech Assets uploader and OTA behavior.
- **SOURCE CHECKS:** Inline JavaScript parses successfully; no duplicate HTML IDs; default phrases remain in the save payload; Lily entries are hidden from the custom list; list starts collapsed. These are source-level checks only.
- **NOT TESTED:** iPhone visual rendering, browser interactions against a live ESP32, NVS persistence after reboot, firmware build, Actions, OTA and hardware wake recognition. No Actions/build/flash/OTA was run by the assistant.
- Commits: 17c886c20effdd0db939e6e74e4a7ba0a3a0b4cf (compact UI); f98bf76dde8f25a09fec1ae89549ebc4fa7e7517 (respect 16-phrase total limit).

## 2026-12-11 — Wake Word save validation correction

- **VERIFIED — source defect:** the Web Admin save path trims leading/trailing whitespace and lowercases phrases, but the ESP32 firmware-side handler rejected repeated whitespace inside a phrase instead of normalizing it. Editing a phrase directly in the list could therefore produce a payload rejected by the backend even when the words themselves were valid.
- **IMPLEMENTED:** the ESP32 firmware-side handler now canonicalizes any run of whitespace to one ASCII space, trims leading/trailing whitespace through the canonicalization pass, lowercases ASCII letters, then applies the existing 2–48 character, English letter/digit, duplicate and enabled-phrase checks.
- **PRESERVED:** 16-phrase total limit, NVS keys/schema, API endpoint and JSON shape, Lily defaults, MultiNet6 runtime, Assets A/B, Gemini, OTA and all other Web Admin behavior.
- **LIMIT:** this source defect explains rejection for phrases containing repeated/internal whitespace. The exact text submitted by the user was not captured, so it is not proven that this was the sole cause of the reported attempt; an over-limit list, duplicate or all-disabled list will still be correctly rejected.
- **SOURCE REVIEW:** normalization algorithm checked against Hi Yan Yan, Yan Yan, Hey Yan Yan, leading/trailing spaces and repeated spaces. C++ compilation, Actions, firmware build, NVS persistence and ESP32 hardware save/reboot behavior are **NOT TESTED**.
- No Web Admin HTML/CSS/JavaScript, API contract, OTA, Assets, partition or firmware version file was changed. Assistant did not run Actions/build/flash/OTA.
- Source commit: `107493d304002760832a5d1c63c1388d4e15419c`.

## 2026-12-11 — Wake Word persistence diagnostics and Standby switch

- **VERIFIED — UI behavior:** the global `Bật nhận diện từ đánh thức khi Standby` checkbox was only included in the explicit `Lưu danh sách từ đánh thức` POST. Changing the checkbox alone did not persist it; reloading before pressing Save reverted it.
- **IMPLEMENTED — Web Admin:** changing the global Standby checkbox now immediately submits the complete current Wake Word configuration through the existing save endpoint. The existing Save button remains available for phrase edits.
- **IMPLEMENTED — firmware-side handler diagnostics:** replaced the single generic validation response with specific reasons for list count, malformed entries, unsupported characters, phrase length, normalized duplicates, no enabled phrase while the global switch is on, and memory allocation failures.
- **IMPLEMENTED — NVS verification:** the firmware-side handler now reports the actual NVS error code and performs read-after-write verification of the global enabled flag and serialized phrase list before reporting success.
- **PRESERVED:** existing API route and payload, NVS namespace/keys/schema, Lily defaults, custom phrase limit, MultiNet6/Assets, Gemini, OTA and partition layout.
- **NOT TESTED:** ESP-IDF C++ compilation, JavaScript execution on iPhone, actual HTTP POST, NVS persistence after reboot, hardware wake recognition. No Actions/build/flash/OTA was run.
- UI commit: `7047e08220167c72dfa0a15d30a3250a03aca9d1`.
- Firmware handler commit: `a73a14d1a8bf6df1ac2ef84f04adeac07478535c`.

### Follow-up implementation commits

- Standby master checkbox now auto-saves the complete current Wake Word configuration on change; explicit Save remains for phrase-list edits. This addresses the previous UI behavior where toggling the master checkbox and reloading without pressing Save reverted it.
- The firmware-side handler now returns the specific validation failure instead of the previous catch-all 400 message, returns the ESP-IDF NVS error name on storage failures, and verifies the persisted master flag and phrase JSON by reading them back.
- Follow-up correction: retain the serialized expected payload before releasing its cJSON buffer, and preserve the first specific validation error rather than overwriting it with the enabled-count check.
- Commits: `7047e08220167c72dfa0a15d30a3250a03aca9d1` (UI autosave), `a73a14d1a8bf6df1ac2ef84f04adeac07478535c` (diagnostics/readback), `00b3c6f5940e8eb4227ca521a77f39e66e9ebdc6` (payload lifetime), `93640b6286c03a44704e4564d88deadf82f3ed96` (validation error preservation).
- **NOT TESTED:** compile, runtime HTTP/NVS, iPhone behavior, reboot persistence and hardware wake recognition. No Actions/build/flash/OTA was run.

## 2026-12-11 — Repository-wide Backend service prohibition and source audit

- **USER DECISION:** ChatAI TPIOS must not use or reintroduce a standalone Backend service anywhere in the project. This is a permanent architecture invariant for firmware, Web Admin, scripts, workflows, configuration, documentation and future features.
- **IMPLEMENTED — repository policy:** added the binding prohibition and terminology boundary to root AGENTS.md and ECC-SHIN/CORE/ECC-SHIN-CORE.md; recorded the decision in PROJECT/TECHNICAL-DECISIONS.md, PROJECT/ARCHITECTURE.md and PROJECT/PROJECT.md.
- **VERIFIED — current repository tree:** no separately deployable Backend application/service project, backend directory, container deployment or standalone backend runtime is present in current main.
- **VERIFIED — Wake Word:** phrase normalization, validation, NVS write and read-after-write verification are implemented inside the ESP32 firmware in web_admin_server.cc. This is device-local request handling, not a remote Backend service.
- **VERIFIED — local server boundary:** web_admin_server.cc starts ESP-IDF HTTP server on the ESP32 and serves the local Web Admin and device APIs. It is intentionally retained; deleting it would break Web Admin, configuration, Assets and OTA-related routes and violate the user's stability constraint.
- **VERIFIED — direct provider boundary:** Gemini Live WSS and Google Models API are direct ESP32-to-Google connections, not a project-owned Backend relay. No intermediary service is present or permitted.
- **VERIFIED — XiaoZhi update services:** scripts/apply_upstream_patches.py removes the upstream XiaoZhi cloud firmware/Assets update checks from the generated application path. Do not re-enable those update services. This is distinct from an explicitly approved XiaoZhi conversation protocol.
- **SCOPE:** documentation and project-policy changes only. No firmware source, Web Admin HTML/JS, local HTTP routes, provider protocol, OTA code, partitions, NVS schema, Assets path or workflow execution was changed.
- **NOT TESTED:** no build, GitHub Actions, flash, OTA or device runtime test was run. Source audit only.
- **Commits:** AGENTS.md 9fcc523421e33aaa614a9f347ad029c4970aa5b2; ECC Core 3ede6846e48c27875a618f23ca5cea8af76d03be; technical decisions 3c15776f8e365d3e7d668d74761705b452452105; architecture d1831feaf74d3eb3992c9c4673de681f63744f27; project memory 37ab2e969787e952a07279f0aec3c216f74be738.


## 2026-12-11 — Wake Word save rejected while Gemini is connected but idle

- **USER-REPORTED:** the custom Wake Word phrase list cannot be saved, and changing “Bật nhận diện từ đánh thức khi Standby” does not persist after reloading Web Admin.
- **VERIFIED — source defect:** WakeWordConfigHandler() rejected POST whenever IsGeminiTransportBusy() returned true. That helper treated both transport=connecting and transport=connected as busy. GeminiLiveProtocol deliberately keeps the transport connected after setup while idle in Standby (phase=ready, transport=connected, setup=complete, session=active). Therefore a healthy connected-but-idle Gemini session was incorrectly treated as an active conversation and the Wake Word NVS save was rejected before reading the POST body.
- **IMPLEMENTED:** commit fdf9d3d9fbd8d70ea6c5d09ac12a5320eaf550d8 adds IsGeminiAudioBusy(), which blocks only while Gemini is connecting, waiting for setup, listening or speaking. The Wake Word save handler now allows the ready/connected/active idle session.
- **SAFETY PRESERVED:** the ota_mutex try-lock remains, so OTA/Assets Flash operations still block the write. Active audio states still block through Gemini listening/speaking and IsXiaozhiAudioBusy(). The existing validation, normalization, NVS transaction, legacy Lily keys and read-after-write verification are unchanged.
- **SCOPE:** only firmware/board/chatai-tpios/web_admin_server.cc changed in the firmware fix. Web Admin HTML/JS and endpoint/schema are unchanged. OTA upload handler, OTA partitions, Assets A/B flow, Speech Assets, Gemini protocol and NVS schema are unchanged.
- **EXPECTED EFFECT:** both the manual phrase-list Save button and the Standby checkbox autosave use the same POST route, so both should now save while Gemini is connected but idle in Standby.
- **NOT TESTED:** ESP-IDF compilation, Actions, firmware installation, live HTTP POST, NVS persistence after page reload/reboot and actual wake recognition. Assistant did not run Actions/build/flash/OTA.
- **NEXT TEST:** user runs the firmware-only workflow and installs the new BIN. With Gemini connected but idle in Standby, toggle the master checkbox and verify success; reload Web Admin and confirm it remains set. Then add/edit a custom phrase, press Save, reload and confirm the phrase remains. Reboot is still required for the updated phrase list to be registered by MultiNet.


## 2026-12-11 — Wake Word canonicalization regression correction

- **USER-REPORTED:** while the device is in Standby, the master “Bật nhận diện từ đánh thức khi Standby” switch still does not save. Adding “hi mimi” returns `Cụm từ bị trùng sau khi chuẩn hóa: hi lily`.
- **VERIFIED — regression path:** commit `7047e08220167c72dfa0a15d30a3250a03aca9d1` added an immediate `change` listener for the master checkbox. That listener calls the same full-list POST transaction as the manual Save button. It therefore exposes any duplicate already present in the in-memory phrase list; the UI does not save only the boolean.
- **VERIFIED — validation mismatch:** the ESP32 handler canonicalizes repeated whitespace and case before duplicate checking. The Web Admin's default-phrase recognition and duplicate checks previously used trim/lowercase only, so a legacy value such as “HI  LILY” could be treated as a custom phrase by the UI but normalize to the built-in “hi lily” on the ESP32. The backend correctly rejected that canonical collision. The exact persisted NVS payload from the user's device is unavailable, so this explains the observed error class but the specific legacy record is not independently confirmed.
- **IMPLEMENTED — commit `93a7fc72c159929147266d420b2a1e658bfcd4cc`: Web Admin now uses one canonical normalizer (trim, collapse whitespace, lowercase) for default recognition and duplicate checks; canonicalizes and deduplicates phrases when loading older saved data; validates canonical duplicates before POST; prevents overlapping saves; and restores the last confirmed master-checkbox value if the save fails.
- **PRESERVED:** four Lily defaults, custom phrase list, 12 custom/16 total limits, server-side validation, NVS transaction/readback, OTA/Assets lock, active audio guards and Gemini protocol. No backend service, new endpoint, new NVS key or partition change.
- **SOURCE-LEVEL TESTS:** canonicalization of “HI  LILY” -> “hi lily”; duplicate legacy default removed; “hi mimi” preserved; “hi mimi” and “Hi Mimi” recognized as equivalent duplicates; all four defaults retained. These logic checks passed in the tool runtime.
- **NOT TESTED:** browser execution on iPhone, JavaScript engine parsing in the embedded page, ESP-IDF build, live POST, NVS reload/reboot and hardware wake recognition. No GitHub Actions/build/flash/OTA was run.
- **NEXT DEVICE CHECK:** user runs firmware-only workflow and installs the new BIN; in Standby, toggle the master switch and reload Web Admin; add “hi mimi”, save, reload, and verify the phrase appears once. Reboot to apply the phrase list to MultiNet.


## 2026-12-11 — Wake Word duplicate Lily compatibility and switch feedback

- **USER-REPORTED:** after the previous Web Admin canonicalization update, the user still saw `Cụm từ bị trùng sau khi chuẩn hóa: hi lily` while `hi mimi` appeared in the custom list. The Standby master checkbox appeared impossible to enable.
- **VERIFIED — checkbox behavior:** the master checkbox is a native HTML checkbox with no static `disabled` attribute and no Wake Word CSS `pointer-events:none` rule. Its `change` listener starts a full-list save. When the server rejects the POST, the catch block restored the last saved (off) value, making a successful touch appear not to register. The finally block releases the temporary disabled state after a completed request.
- **IMPLEMENTED — commit 4bc7460c21ed952f44259a62edad5e2cfae6cc75 (server handler):** duplicate canonical entries are still rejected for custom phrases. Repeated canonical entries that are one of the four built-in Lily defaults are collapsed to one entry; if any duplicate default is enabled, the retained default is enabled. This is a narrow compatibility repair, not a general duplicate-validation bypass.
- **IMPLEMENTED — commit 9a2d57e771377bbaaaffaabb5971ae4bba706ec8 (Web Admin):** after a failed POST, keep the user's attempted checkbox state visible and show explicitly that it has not been persisted. The control is unlocked in finally and can be changed again. This prevents the UI from visually undoing the touch.
- **IMPLEMENTED — commit c8075cea4eadd2d286fa86ac3e331fa337c44b0e:** use a vector iterator offset for the retained default's normalized array index.
- **VERIFIED source:** the custom duplicate error path remains; only duplicate Lily defaults are tolerated. Web Admin still canonicalizes/deduplicates loaded entries. No NVS data is erased or reset.
- **NOT TESTED:** browser execution on iPhone, HTTP payload from the user's live device, firmware compilation, NVS persistence/reload/reboot, MultiNet wake recognition. No Actions/build/flash/OTA was run.
- **Important diagnostic boundary:** the screenshot's error wording is consistent with server-side validation, but the actual POST body and device NVS contents are not available. The precise source of the duplicate default entry on the device remains unverified; the new server-side compatibility handling prevents duplicate built-in defaults from blocking the save while retaining custom duplicate rejection.


## 2026-12-11 — MultiNet6 sensitivity control and visible Lily defaults

- **USER-REQUESTED:** pause further attempts to repair custom Wake Word phrase saving; add a real sensitivity control and show the four built-in Lily phrases again.
- **DECISION:** custom phrase-save debugging is paused. No further change was made to `/api/wake-word/config`, its validation, custom phrase persistence, or NVS phrase list in this task.
- **VERIFIED SDK API:** ESP-SR `esp_mn_iface_t` exposes `set_det_threshold(model_data, det_threshold)`; its header documents a valid range of `0.0`–`0.9999`. The pinned XiaoZhi CustomWakeWord already calls this API during initialization. Official ESP-SR command-word documentation: https://docs.espressif.com/projects/esp-sr/en/latest/esp32/speech_command_recognition/README.html
- **IMPLEMENTED — commit 75f42c15592f956feff545371a350c0b65c7fed3:** the reproducible upstream patch script exposes a serialized runtime threshold setter through CustomWakeWord → AfeAudioEngine → AudioEngine → AudioService. The setter locks the same input mutex as `detect()`, avoiding concurrent threshold changes during inference. It reads NVS key `wake_word/sensitivity` at MultiNet initialization.
- **IMPLEMENTED — commit 0d05864d93b0022285ec49ac8334c35ea3557ec0:** separate GET/POST `/api/wake-word/sensitivity` endpoint validates 1–10, writes and reads back NVS, then applies the live MultiNet threshold when the engine is initialized. If not initialized, the value is saved and applied at next initialization.
- **IMPLEMENTED — commits 35c9160667820d678c038e2adfe7f9470da3281e and 6a1deb63c58ee4df1b8b098056217837bbe4c1e5:** Web Admin displays all four defaults separately with their enabled state and adds a 1–10 sensitivity slider. Higher UI values map to a lower probability threshold: 1→0.50, 7→0.20, 10→0.05. Default is 7 (same threshold 0.20 as the existing configured default). This is an engineering mapping, not an empirically calibrated accuracy scale.
- **PRESERVED:** MultiNet6 model and Assets image; no model retraining, microphone gain changes, physical partition changes, Backend, or custom phrase save code changes.
- **SOURCE-LEVEL CHECKS:** upstream patch anchors exist at the pinned XiaoZhi revision; SDK setter API and numeric range confirmed; endpoint, NVS verification, live setter and UI wiring present. Mapping is monotonic and preserves existing default threshold.
- **NOT TESTED:** patch script execution against a full prepared checkout, ESP-IDF compilation, HTTP/NVS on device, live threshold application, iPhone rendering, reboot persistence and measured false-positive/false-negative rates. No Actions/build/flash/OTA was run.
- **USER TEST NEEDED:** use slider in Standby; confirm status says saved and applied immediately (or saved for next initialization); test levels 5, 7 and 9 in the same environment. Report changes in false triggers or missed detections.


## 2026-12-11 — Web Admin URI router capacity and runtime diagnostics

- **VERIFIED root cause:** WebAdminServer::Start() declared 29 URI handlers while hard-coding config.max_uri_handlers = 27. ESP-IDF rejected a later registration. The previous failure branch stopped the entire HTTP server, taking down Web Admin while the rest of the firmware could continue.
- **IMPLEMENTED — commit 29aa4f1dff2a91f4795cdf9993b789bf8cadafed:** route count is derived directly from sizeof(routes) / sizeof(routes[0]); handler capacity is derived from that count plus four explicit reserve slots. A compile-time bound check prevents exceeding the ESP-IDF uint16_t configuration range. Root / and /api/status are registered first.
- **IMPLEMENTED — same server change:** registration attempts every declared route, records each failure (URI and ESP error), logs degraded state and does not stop the whole HTTP server because one route failed. Root and status endpoints are prioritized so partial registration can still be inspected when possible.
- **IMPLEMENTED — commit 1e6c372c60bb9874db9e634e4ac09024156376de:** /api/status exposes declared, registered, capacity, free slots, failure count, readiness, risk level, last failed URI and error. Web Admin System Overview displays a dedicated HTTP Router panel with safe/warning/critical status.
- **IMPLEMENTED — commit dbf9584192399e06dec7ea63b8387206174b925c:** use a literal 16-bit bound in the compile-time assertion to avoid depending on macro availability.
- **DESIGN GUARANTEE:** adding a route to the single route table automatically increases handler capacity; developers no longer need to manually synchronize a separate numeric limit. Four reserve slots provide explicit headroom.
- **NOT TESTED:** ESP-IDF compilation, device startup, actual HTTP registration, iPhone Web Admin rendering and injected registration-failure behavior. No GitHub Actions, build, flash or OTA was run by the assistant.
- **USER VERIFICATION:** after build/install, System Overview → HTTP Router should show registered == declared, failures == 0, four reserve slots and STABLE. A registration failure should show a critical warning and the last failed URI/error; server should continue instead of being stopped by the first failed route.


## 2026-12-16 — OLED standby clock golden baseline recorded

- **USER-CONFIRMED:** user reports the current OLED clock presentation is OK.
- **SOURCE BASELINE:** `4b47b7c8dbac48ebda063a2c82422f578b26e311` — restores the per-digit flip animation in `scripts/apply_upstream_patches.py`.
- **APPROVED CLOCK GEOMETRY:** row translate Y = 4; each digit label width = 15 and height = 32; X transform scale = 384; Y transform scale = 320.
- **REQUIRED ANIMATION:** independent per-digit flip; vertical collapse 320→0, update character at midpoint, expand 0→320; 260 ms linear animation over values 0–512. Preserve reset/cancellation behavior for non-idle state, invalid time and initialization.
- **DATE:** preserve the current DD/MM/YYYY label and its existing dimensions/scales; do not redesign it as part of clock-only work.
- **CHANGE CONTROL:** these geometry and animation values are now the approved OLED clock reference. No removal, replacement, resizing, repositioning or timing/easing change without explicit approval. Keep all unrelated working firmware paths untouched.
- **DOCUMENTATION:** `docs/baseline/OLED_UI_BASELINE.md` updated in commit `715e7093cb306bacb1f2ee2e2ad0f10e5c865bf8`.
- **VERIFICATION LIMIT:** source values and patch behavior were inspected. User reports the display is OK. Exact installed artifact correspondence and any fresh build are not independently verified in this documentation task. The observed release metadata commit `7878479c011134f4eb0bf0d47cf67687235f0b6c` only reserved firmware version 121; it is not evidence of a build or installation.
- No firmware source, Actions workflow, build, flash or OTA was changed or run for this documentation update.
## 2026-12-16 — Roboto Condensed Bold clock font trial

- **IMPLEMENTED — SOURCE:** added firmware/board/chatai-tpios/roboto_condensed_bold_20.c as a dedicated LVGL 9.5 font (20 px, 4 bpp).
- **GLYPH SUBSET:** exactly 11 glyphs (digits 0–9 and colon); 742 bytes of bitmap data. The source's extra punctuation glyphs were removed and cmap/glyph indices remapped.
- **CLOCK-ONLY ASSIGNMENT:** LV_FONT_DECLARE(roboto_condensed_bold_20) and lv_obj_set_style_text_font() are inserted for the existing eight clock labels only. BUILTIN_TEXT_FONT, date and other labels are unchanged.
- **BUILD INTEGRATION:** confirmed the pinned upstream main/CMakeLists.txt includes board-local *.c files; no CMake or dependency changes are needed.
- **LICENSING:** retained Roboto Project copyright and SIL OFL 1.1 in OFL-RobotoCondensed.txt.
- **PRESERVED:** approved geometry, placement, DD/MM/YYYY date, digit-flip behavior and 260 ms animation; no unrelated firmware changes.
- **SOURCE REVIEW:** exact patch anchors checked; font contains one cmap covering U+0030–U+003A and 12 descriptors (reserved + 11 glyphs); no percent or hyphen glyph mapping remains.
- **NOT TESTED BY ASSISTANT:** patch script execution against a full prepared upstream checkout and an independent ESP-IDF compile. **USER-CONFIRMED:** the user installed the firmware and reports the Roboto Condensed Bold font displays successfully and looks very good on the physical OLED. No Actions/build/flash/OTA was run by the assistant.
- **USER HANDOFF — COMPLETE:** the user has evaluated and accepted the physical OLED font. Reuse Roboto Condensed Bold as the standard clock font, together with the existing 260 ms per-digit flip animation; do not tune or replace either without explicit approval.



## 2026-12-16 — Roboto Condensed Bold accepted as the OLED clock standard

- **USER-CONFIRMED:** after installing the firmware containing commit `b9443da9aaf9580eaf470a434ea77a19d7504cab`, the user reports the font change succeeded on the physical OLED and the clock font looks very good.
- **DECISION:** Roboto Condensed Bold is no longer an unverified font trial. It is the approved standard font for the OLED clock and must be reused for future clock changes.
- **COMBINED BASELINE:** preserve this font together with the existing independent per-digit flip animation (260 ms, vertical collapse/swap/expand), geometry, position and date configuration documented in `docs/baseline/OLED_UI_BASELINE.md`.
- **CHANGE CONTROL:** do not replace or restyle the clock font, remove/change the flip animation, or alter the other baseline properties unless the user explicitly approves that specific change. A request to change one property does not authorize changing the others.
- **SOURCE REFERENCE:** font implementation commit `b9443da9aaf9580eaf470a434ea77a19d7504cab`; animation baseline commit `4b47b7c8dbac48ebda063a2c82422f578b26e311`.
- **VERIFICATION LABEL:** physical OLED appearance is USER-REPORTED / USER-CONFIRMED. No new build, GitHub Actions run, flash or OTA was performed for this documentation update.
