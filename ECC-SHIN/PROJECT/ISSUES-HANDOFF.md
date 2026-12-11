# ChatAI TPIOS — Issues & Handoff

## Current known verification limits
- Physical board pin routing and complete audio/Gemini conversation: NOT TESTED by this documentation integration.
- Installed partition table on the physical device: NOT TESTED independently.
- Repository README documents direct Gemini Live, but any future change must verify current source and configuration rather than relying on prose alone.
- Web Admin uses HTTP and NVS encryption is not enabled according to README; keep it on a trusted LAN.

## Handoff checklist
- [ ] Confirm current branch is `main`.
- [ ] Read root `AGENTS.md` and ECC Shin Core.
- [ ] Load all five project memory files.
- [ ] Inspect current source and configuration related to the task.
- [ ] Label evidence accurately.
- [ ] Present exact file scope, risks and validation plan.
- [ ] Obtain approval before changes.
- [ ] Obtain separate approval before Actions/build/flash/OTA/deploy.
- [ ] Review diff and report commit plus untested areas.

## Stop conditions
Stop and ask if repository HEAD changed unexpectedly, branch is not `main`, relevant evidence is missing, Web Admin baseline may be affected, or the requested scope exceeds approval.


## Gemini wake feature — current implementation boundary

- IMPLEMENTED (source): Web Admin manual wake endpoint and Gemini-tab button. It uses the same Application::ToggleChatState() event path as the physical BOOT click and accepts requests only from same-origin Web Admin while the device is idle.
- BLOCKED / NOT IMPLEMENTED: English voice wake phrase list (Hi Lily, Hey Lily, Hello Lily, Lily). The pinned XiaoZhi source has a MultiNet CustomWakeWord path and the ESP32-S3 supports English MultiNet, but the current project configuration selects WAKE_WORD_DISABLED; no proof exists that an English MultiNet model is present in the board's assets partition. Model delivery must not be improvised through OTA or by rewriting/erasing the assets partition.
- Next: establish whether the current device assets already contain an English MultiNet model. If not, present an explicit assets-update plan and its partition/data impact for approval before any flash/update mechanism is changed.


## MultiNet assets preflight — 2026-12-10

- User approved a strictly read-only check before any MultiNet/assets modification.
- Implemented status diagnostics: assets partition descriptor + first 12 bytes, runtime wake engine state, and active wake-word list.
- No flash writes/erases, NVS changes, assets mounting, partition-table changes, or OTA changes.
- Next: user installs the resulting app firmware and shares the displayed Gemini-tab diagnostics; only then decide whether the existing assets contain the required English MultiNet model and whether an assets-update path is needed.
- MultiNet activation and English wake phrases are NOT implemented by this preflight.

## MultiNet6 / Assets A-B handoff (2026-12-10)
- Device diagnostics: 8 MiB Assets partition found; header readable; no wake model loaded; detector stopped; no runtime phrases.
- XiaoZhi source pin: `4de00aed740595a8713b01f8332b9b2cf30685bc`; ESP-SR version recorded as 2.4.7.
- User approved logical A/B slots inside the existing 8 MiB Assets partition. Do not change the physical partition table or LongTermMemory at `0x720000`, size `896 KiB`.
- Build must publish a separate `chatai-tpios-assets-<version>.bin`; never put it inside the application-only OTA ZIP.
- Web Admin upload writes only the inactive 4 MiB slot, validates checksum/index/mn6_en/four phrases, then updates the NVS active-slot key and restarts.
- Interrupted uploads must leave the active slot unchanged. Firmware falls back to the other slot if selected slot checksum fails.
- Wake phrase toggles persist in NVS and are applied after reboot.
- Assistant must not run Actions/build/flash/OTA. User runs workflow and installs manually.
- Actual microphone recognition accuracy remains NOT TESTED until hardware testing.

## MultiNet6 / Assets A-B implementation status (2026-12-10)
- Implementation commits: `0551a7dd`, `b017e89a`, `0a624448`, `855aa62b`, `4e6cf58c`, `2397fae1`, `92882541`, `fef1b6b4` (all on `main`).
- Web Admin APIs: `GET/POST /api/wake-word/config`; `POST /api/assets`.
- Wake phrases: `hi lily`, `hey lily`, `hello lily`, `lily`; defaults enabled; NVS controls applied at reboot.
- Assets logical layout: A = offset 0, B = offset 4 MiB, each 4 MiB within the existing 8 MiB `assets` partition. NVS namespace `assets_ab`, key `active`.
- Upload writes inactive slot only, checks checksum/index/model/phrase list, then changes active slot. If both logical slots are invalid and the legacy image claims more than 4 MiB, uploader refuses before erasing anything.
- Firmware boot checks active slot checksum and falls back to the opposite valid slot. Legacy in-place Assets downloader is disabled.
- Workflow publishes separate `chatai-tpios-assets-<version>.bin`; application OTA ZIP remains exactly one firmware BIN.
- No physical partition table, OTA handler, OTA partitions or LongTermMemory region changed.
- Validation: inline Web Admin JavaScript syntax PASS; source-level anchor review performed. Python patch script execution, ESP-IDF C++ compile, build artifact size, runtime model load, A/B interruption recovery and microphone recognition are NOT TESTED.
- User must run GitHub Actions, install firmware OTA, download separate Assets BIN from the same release, then upload via Web Admin Gemini tab. Do not ask user to send PC/serial logs.

## Final source review additions (2026-12-10)
- `575b8eca`: Web Admin Assets validator now strips the upstream `ZZ` prefix and parses ESP-SR model metadata to require `mn6_en`.
- `b47b9bf0`: old assets download URLs are ignored safely; existing active Assets still proceed to normal mount/apply.
- `17caa7fe`: no MultiNet audio processing occurs when all wake phrases are disabled.
- `d3957850`: workflow runs `scripts/verify_assets_image.py` before publishing the separate Assets BIN.
- Build verifier checks 4 MiB size, packed header/payload length, checksum, 44-byte asset table, `ZZ` magic, JSON, English commands, and the ESP-SR model table.
- No build or hardware test was run. User still must run Actions and verify the firmware/Assets installation.

## Workflow #118 result (2026-12-10)
- Run #118 / ID `48520873237` failed during C++ compilation of generated `main/assets.cc`.
- Exact cause: `std::min(sizeof(buffer), payload_size - consumed)` mixed `unsigned int` and `size_t`.
- Fixed in `5732550e461f0017a08d6ea0481e50e7f8007ee8` using explicit `std::min<size_t>` and casts.
- Run #118 was based on earlier commit `575b8eca`, not final current main. Artifact preparation steps were skipped; do not use artifacts from this run (none were published).
- The run's release-version reservation advanced `firmware-version.txt` to 80; next manual workflow run will reserve the next number.
- Additional current-main fixes after the run: heap-backed model metadata validation (`8ea48ac0`), larger upload chunks (`dd03e450`), and accurate disabled-detector status (`f8fd4219`).
- Assistant did not trigger or rerun Actions. User must manually dispatch a fresh workflow against current main.


## Workflow #119 result and correction (2026-12-10)
- Run #119 / ID `48522119253` failed during ESP-IDF C++ compilation in generated `main/assets.cc`, function `ValidateChatAiAssetsSlot`.
- Exact cause: local `uint8_t buffer[2048]` produced a 2080-byte stack frame, exceeding the project compiler limit `-Werror=frame-larger-than=1536`.
- IMPLEMENTED: commit `e34e5964c6a815fa8be48d315431b57cfd15dba9` reduces only the boot-time checksum buffer to 1024 bytes and documents the stack-limit reason. Checksum algorithm and logical A/B layout are unchanged.
- Run #119 produced no firmware/Assets artifacts; all artifact and release steps were skipped.
- Rebuild is required against current `main`. Assistant did not trigger or rerun Actions. C++ compilation and generated Assets verification remain NOT TESTED after this correction.
 
## Assets upload stall at early progress (2026-12-10)
- USER-REPORTED: iPhone Web Admin Assets BIN upload (~4.1 MB) stopped around 6%.
- VERIFIED (source): `AssetsUploadHandler()` erased the entire 4 MiB inactive slot before its first `httpd_req_recv()`. During that erase, the HTTP handler did not drain the request body; the TCP receive window could fill and block browser upload progress.
- IMPLEMENTED: commit `01ec4a8b08a9366ee6e42dda2d519a6dd0c20e81` changes the handler to receive each 4 KiB block first, then erase the corresponding sector and write that block. It keeps bounded RAM use and only touches the inactive slot.
- Preserved: `POST /api/assets`, current Web Admin UI/XHR flow, A/B active-slot switch after full validation, checksum/model checks, OTA handler/partitions, physical partition table and LongTermMemory.
- Failure before active-slot switch leaves the selected active slot unchanged. A partially written inactive slot is not activated.
- NOT TESTED: ESP-IDF compile, upload on iPhone, real flash timing, interrupted-upload hardware test. User must run the workflow and perform the device upload; assistant did not run Actions/build/flash/OTA.

## Assets upload stall at late progress (2026-12-10)
- USER-REPORTED: on the old installed firmware (the user has NOT yet rebuilt/installed commit `01ec4a8b08a9366ee6e42dda2d519a6dd0c20e81`), the first upload stopped near 6%; after refreshing Web Admin, a retry advanced to roughly 78–96% and then stopped.
- VERIFIED (frontend): `xhr.upload.onprogress` reports browser-side request-body transmission only. It does not report Flash erase/write or server-side validation. `xhr.onload` occurs only after the server response is received.
- VERIFIED (server source): before reading the request body, the handler may run `ValidateAssetsSlot()` over an existing slot. That routine reads the payload and computes its checksum. The legacy-layout guard can perform additional slot validation. After all bytes are written, the handler runs full target-slot validation (checksum, index, wake phrases and ESP-SR model metadata) before changing the NVS active slot.
- DIAGNOSIS LIMIT: the 78–96% observation is from the old firmware and cannot validate or invalidate commit `01ec4a8`. The percentage alone cannot identify whether the delay was in network receive, Flash write, or server validation. No exact cause for this late-stage symptom is yet VERIFIED.
- IMPLEMENTED: commit `3cd5db15b734f05c8e73e1caad74b52f866ca1ec` distinguishes iPhone request-body transmission from ESP32 server processing in the Web Admin. When the browser finishes sending the body, the UI says it is waiting for ESP32 Flash write/checksum/model validation. Timeout/error text now reports whether the browser had finished sending the body and the last known percentage.
- SAFETY: this UI-only change does not alter the Assets A/B writer, validation rules, active-slot switching, partitions, LongTermMemory, or OTA.
- NOT TESTED: current-main firmware build, iPhone upload against the new streaming writer, actual Flash timing, and interruption/recovery on hardware. Do not treat the UI wording as proof that ESP32 received or validated the complete file.
- Next verification: user must build/install current `main` manually, then retry Assets upload once. If it still stops before 100%, the browser-side percentage identifies that request transmission did not complete; if it reaches 100% but no HTTP result arrives, the remaining delay is server-side or connection/response handling and needs a separate targeted trace.

## Assets upload receive-timeout and preflight correction (2026-12-10)
- USER-REPORTED: after installing a newer firmware, Assets BIN upload still starts and then stalls. The exact progress percentage and whether the browser reached 100% were not supplied; the runtime stage is therefore not yet identified.
- VERIFIED (current source before correction): `AssetsUploadHandler()` treated every `httpd_req_recv()` result `<= 0` as an interrupted upload. It did not distinguish `HTTPD_SOCK_ERR_TIMEOUT` from a peer disconnect.
- VERIFIED (ESP-IDF v6.1 source, matching the repository workflow): `HTTPD_DEFAULT_CONFIG()` sets `recv_wait_timeout = 5` seconds; `HTTPD_SOCK_ERR_TIMEOUT` is `-3`. `httpd_req_recv()` returns a receive timeout without decrementing the request's remaining body length, so the URI handler can retry; after an unrecoverable receive error, the handler must return an error so the server closes the failed session. References: [ESP-IDF v6.1 http server header](https://github.com/espressif/esp-idf/blob/v6.1/components/esp_http_server/include/esp_http_server.h) and [HTTP server API](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32/api-reference/protocols/esp_http_server.html).
- VERIFIED (current source before correction): before reading the request body, the handler validated the selected slot and then independently revalidated slot A and slot B for the legacy-image guard. This duplicated full-slot checksum/index scans and delayed the first body read.
- IMPLEMENTED: commit `0cd4671174aae2ab165e7d06dbde347948b2a7f7` (`Fix Assets upload receive timeouts and preflight stalls`).
  - Retry `HTTPD_SOCK_ERR_TIMEOUT` up to 12 consecutive 5-second receive windows (about 60 seconds without incoming data); reset the counter whenever bytes arrive.
  - Distinguish a timeout from a disconnected/failed socket. Timeout returns HTTP 408 with received/written byte counts; hard socket failure returns `ESP_FAIL` so ESP-IDF closes the failed session.
  - Validate the selected slot once and inspect the fallback only if the selected slot is invalid. Preserve the legacy >4 MiB overlap guard.
  - Add stage timing and diagnostic logs: preflight duration, heap/largest block, receive progress every 256 KiB, bytes received/written, validation duration/result, and active-slot NVS switch.
  - Add byte counts and stage durations to the successful JSON response. The existing Web Admin XHR already displays the server's `error` field; no HTML/CSS/JS or UI layout was changed.
- SAFETY: writes remain confined to the inactive 4 MiB slot. Active-slot NVS selection still occurs only after full checksum/index/model/phrase validation. An interrupted receive, erase/write failure, or validation failure does not intentionally change the active slot. Physical partition table, LongTermMemory, OTA handler and OTA partitions are unchanged.
- SOURCE REVIEW: commit diff contains only `firmware/board/chatai-tpios/web_admin_server.cc`; the OTA handler body is unchanged. Source-level assertions confirmed timeout retry, the bounded retry count, selected-slot/fallback flow, validation-before-active-switch, and unchanged OTA handler tail.
- NOT TESTED: ESP-IDF C++ compilation, GitHub Actions, firmware installation, iPhone upload, flash timing, timeout recovery and active-slot interruption behavior on hardware.
- DIAGNOSIS LIMIT: the timeout handling and duplicate preflight scans are verified source defects. They are plausible contributors to the reported stall, but the exact cause of the user's current runtime stall remains NOT VERIFIED until this commit is built/installed and the resulting Web Admin error/progress is observed.
- FOLLOW-UP IMPLEMENTED: commit `b7c4307432c30f63306493ce3d0248377e888b68` adds byte counts and stage timings to the existing Web Admin success/error message, plus separate Flash erase/write progress logs. This uses the current XHR's existing `data.message` / `data.error` display; `web_admin.html` remains unchanged.

## Assets upload disconnect around 23% — runtime diagnostics (2026-12-10)

- USER-REPORTED: after installing the latest Assets-upload firmware, iPhone Web Admin reports: "Mất kết nối khi gửi Assets (đã gửi 23%)."
- VERIFIED (frontend source): the message is emitted only by the Assets XHR `onerror` handler while `xhr.upload.onload` has not fired. The percentage is browser-side upload progress; it is not an ESP32 receive or Flash-write counter. The XHR does not surface an HTTP status/body through this network-error branch.
- VERIFIED (build workflow): this repository builds with ESP-IDF `v6.1`, not `v6.1.1`. The earlier v6.1.1 version label in this handoff's timeout note was inaccurate; the exact v6.1 tag was inspected for this task.
- VERIFIED (ESP-IDF v6.1 source): `HTTPD_DEFAULT_CONFIG()` sets `recv_wait_timeout = 5` seconds and `HTTPD_SOCK_ERR_TIMEOUT = -3`. The URI dispatcher closes the session when a handler returns anything other than `ESP_OK`. The `httpd_req_recv()` documentation requires an error return from the URI handler after an unrecoverable receive error so the failed session is cleaned up.
- VERIFIED (handler semantics): the timeout branch's `SendError(...)` followed by `return ESP_FAIL` is not by itself a source defect. It attempts the 408 response and then closes the incomplete HTTP session, as required after the receive failure. Changing this to `ESP_OK` would leave an incomplete request on a reusable session and is not an appropriate generic fix.
- VERIFIED (ESP-IDF v6.1 ESP32-S3 flash documentation): SPI1 flash erase/write operations disable caches by default; non-IRAM-safe interrupts are disabled and other tasks are suspended during the operation. This is a plausible contributor to intermittent network stalls during repeated sector erase/write, but no device timing or Wi-Fi trace yet proves it caused this particular 23% failure.
- IMPLEMENTED: commits `6a2ac6331a6a23d95f18e5a3523ec8e71e30387c` and `7cc0c070b54eda24dcbc6cb41085687c3b04ccb0` add a read-only diagnostic endpoint: `GET /api/assets/diagnostics`.
  - Captures request size, ESP32 bytes received/written, current upload stage/result, last receive result, timeout counts, receive gaps, last/max/total erase and write times, free heap/largest block, HTTP server task stack high-water mark, current Wi-Fi connection/RSSI, last station disconnect reason observed since boot, reset reason, active Assets slot and handler return/session-close intent.
  - Diagnostics are held in RAM only. No NVS writes, Flash writes/erases, partition changes, or background polling are added by the endpoint.
  - Existing Web Admin HTML/JavaScript, XHR behavior, OTA handler, physical partition table, A/B slot layout and LongTermMemory are unchanged.
  - A/B safety remains: writes target only the inactive slot and the active-slot NVS switch remains after full target validation.
- DIAGNOSIS STATUS: the exact runtime cause of the 23% disconnect remains NOT VERIFIED. The 23% figure alone cannot distinguish Wi-Fi loss, a hard socket error, receive timeout, or a Flash-related service gap.
- NOT TESTED: ESP-IDF compile, GitHub Actions, firmware installation, iPhone upload, actual Flash timing, and runtime diagnostic endpoint on hardware. No Actions/build/flash/OTA was run by the assistant.
- Next verification: after the user builds/installs current `main` and reproduces one failed upload, open `/api/assets/diagnostics` on the same Web Admin host in Safari and share the JSON. If the ESP32 rebooted during the attempt, the in-RAM attempt record will have reset; the endpoint will still report the current reset reason.

 
## Assets BIN upload — resolved checkpoint (2026-12-10)
- **SUPERSEDES the earlier open “Assets upload disconnect around 23%” follow-up**: the user has now installed the later correction and reported success.
- Final fix: commit `c315af0129182acb389b88dfcb33663c47a6f2dc`, one file only: `firmware/board/chatai-tpios/web_admin_server.cc`.
- New data flow: receive complete BIN into PSRAM first; do not touch Flash during HTTP body reception; after full receive, erase/write only the inactive A/B slot. Copy each write block into a dedicated internal-RAM staging buffer before `esp_partition_write()`.
- USER-REPORTED: Assets now works after installing the updated firmware; the user also reports wake/activation works. Do not elevate this to independently verified assistant hardware testing.
- The supplied failure snapshot and source investigation are fully documented in `docs/ASSETS_UPLOAD_TROUBLESHOOTING.md`. The exact internal LWIP error behind `EIO` was not conclusively identified; the fix removed the coupled receive/Flash phase and the user reports success.
- OTA handler and upload UI, OTA partitions, physical partition table, A/B layout, validation and active-slot switch semantics were preserved.
- **Next action: none.** Do not keep changing the Assets path or request another diagnostic upload unless the user reports a new reproducible failure. If a regression is reported, compare it against this checkpoint and make one narrowly scoped change.
- Assistant did not run GitHub Actions, build, flash or OTA.


## Wake Word configuration save — source fix committed (2026-12-11)

- **USER-REPORTED:** phrase list Save fails; the master checkbox “Bật nhận diện từ đánh thức khi Standby” reverts after Web Admin reload.
- **VERIFIED root cause in source:** WakeWordConfigHandler() used IsGeminiTransportBusy(), which returns true for every transport=connected session. Gemini Live intentionally stays connected in Standby with setup=complete and session=active; this idle-ready state was therefore incorrectly rejected as busy.
- **IMPLEMENTED:** commit fdf9d3d9fbd8d70ea6c5d09ac12a5320eaf550d8 adds IsGeminiAudioBusy() and uses it for the Wake Word save gate. It blocks connection setup and active listening/speaking, but permits a ready/connected/active idle Gemini session.
- **Preserved guards:** ota_mutex try-lock remains; active XiaoZhi/device audio states remain blocked. This prevents overlapping NVS write with OTA/Assets Flash operations and avoids writing during active audio.
- **Preserved behavior:** same POST /api/wake-word/config, JSON schema, four Lily defaults, 12 custom phrase UI allowance, 16 total API limit, validation/normalization, NVS keys and read-after-write verification. No Web Admin HTML/JS changes.
- **Not touched:** OTA handler/partition logic, Assets A/B code, Speech Assets image, Gemini Live protocol, Bluetooth and audio pipeline.
- **NOT TESTED:** compile, GitHub Actions, firmware installation, actual POST/NVS readback, reload/reboot persistence and wake recognition. No Actions/build/flash/OTA was run by the assistant.
- **Next step:** user builds/installs current main, then verifies the master switch survives reload and the custom phrase list survives reload. Reboot to activate the saved MultiNet phrase list. If the POST still fails, capture only the exact error text now shown in the Wake Word status area; the detailed NVS/validation diagnostics remain enabled.


## Wake Word Standby checkbox and “hi mimi” duplicate — current fix (2026-12-11)

- **USER-REPORTED:** Standby master switch still fails; adding “hi mimi” reports duplicate after normalization: “hi lily”.
- **Regression trace:** `7047e08220167c72dfa0a15d30a3250a03aca9d1` added checkbox autosave by calling the full phrase-list save function. The manual Save button and checkbox therefore submit the same entire phrase array.
- **Source defect:** server canonicalization collapses repeated whitespace and lowercases before duplicate detection; the Web Admin previously used only trim/lowercase for `isDefaultWakeWord` and phrase duplicate checks. A legacy phrase with whitespace/case variation could be classified as custom in the browser, then collide with a Lily default after server normalization. The reported backend error confirms a canonical collision in the submitted payload; the exact device NVS entry is not visible from source and remains unverified.
- **Implemented:** `93a7fc72c159929147266d420b2a1e658bfcd4cc` updates only `firmware/board/chatai-tpios/web_admin.html`: shared canonical normalization; normalize/deduplicate loaded legacy entries; canonical duplicate validation before POST; serialize one copy of each default; prevent overlapping saves; revert the master checkbox to its last confirmed value on failure.
- **Earlier guard fix remains:** `fdf9d3d9fbd8d70ea6c5d09ac12a5320eaf550d8` permits Gemini connected+ready+idle and retains OTA/Assets and active-audio guards. No source evidence currently proves the remaining checkbox failure is caused by that guard; actual device runtime states at POST time were not captured. Do not loosen safety guards without new evidence.
- **NOT TESTED:** embedded-browser runtime, firmware build, ESP32 HTTP/NVS behavior, reload/reboot persistence and wake recognition. No Actions/build/flash/OTA was run by the assistant.


## Wake Word persistent duplicate/default and master switch feedback — 2026-12-11

- **USER-REPORTED:** `hi mimi` displayed but Save reported canonical duplicate `hi lily`; master Standby checkbox appeared not to accept a tap.
- **VERIFIED source:** checkbox is native and has no static disabled attribute or CSS pointer-events block. The change listener submits the full phrase list; failed POST catch restored the last saved checkbox state, visually undoing the tap. The finally path unlocks the checkbox after a completed request.
- **Implemented:** server commit 4bc7460c21ed952f44259a62edad5e2cfae6cc75 tolerates repeated canonical forms only for the four built-in Lily defaults, collapses them to one, and preserves enabled=true if any duplicate default is enabled. Duplicate custom phrases remain rejected.
- **Implemented:** Web Admin commit 9a2d57e771377bbaaaffaabb5971ae4bba706ec8 keeps the attempted master-switch value visible after failure and states clearly that it is not saved; finally still unlocks controls. Iterator-index cleanup: c8075cea4eadd2d286fa86ac3e331fa337c44b0e.
- **No NVS erase/reset.** No change to OTA, Assets, Gemini protocol, audio or MultiNet registration.
- **NOT TESTED:** live iPhone Safari interaction, device POST/NVS, firmware build and hardware recognition. User must install firmware built from current main before retest.
- **Still unknown:** exact POST body and actual device NVS contents. The screenshot suggests server duplicate validation but does not expose the payload. The compatibility fix is deliberately limited to built-in Lily duplicates; custom duplicates remain errors.


## Wake Word sensitivity and built-in phrase visibility — 2026-12-11

- **Custom phrase save:** explicitly PAUSED per user request. Do not continue speculative fixes to `/api/wake-word/config` or custom phrase NVS persistence unless user reopens the issue.
- **Implemented runtime sensitivity:** ESP-SR `set_det_threshold()` is exposed through the pinned upstream patch pipeline. A dedicated endpoint stores `wake_word/sensitivity` (1–10) and calls the runtime setter if MultiNet is initialized; otherwise it applies on next initialization. UI mapping: 1→0.50, 7→0.20, 10→0.05; higher UI value means lower probability threshold/more sensitive.
- **Visible defaults:** Web Admin renders `hi lily`, `hey lily`, `hello lily`, `lily` in a separate visible panel and displays their loaded enabled/disabled states. Custom list remains separate.
- **Commits:** patch pipeline `75f42c15592f956feff545371a350c0b65c7fed3`; server endpoint `0d05864d93b0022285ec49ac8334c35ea3557ec0`; UI `35c9160667820d678c038e2adfe7f9470da3281e`; UI styling `6a1deb63c58ee4df1b8b098056217837bbe4c1e5`.
- **NOT TESTED:** patch execution, firmware build, live API/NVS, actual recognition sensitivity or iPhone display. No Actions/build/flash/OTA was run.


## Web Admin router registration regression — hardened on 2026-12-11

- Root cause was 29 declared HTTP URI handlers against a hard-coded capacity of 27. A registration failure caused the old startup path to call httpd_stop(), shutting down all Web Admin routes.
- Capacity now derives from the actual route array plus four reserve slots; there is no manually synchronized route-count constant. A compile-time bound check guards the ESP-IDF 16-bit field.
- Root / and GET /api/status are registered first. Registration proceeds through the complete table, logging and recording every failed URI/error. A failed route no longer causes the whole HTTP server to be stopped.
- GET /api/status supplies live router diagnostics; System Overview displays declared/registered/capacity/free/failures and safe/warning/critical state plus the last failed URI/error.
- Source commits: 29aa4f1dff2a91f4795cdf9993b789bf8cadafed (server), 1e6c372c60bb9874db9e634e4ac09024156376de (Web Admin UI), dbf9584192399e06dec7ea63b8387206174b925c (portable static bound), 4065c6745932275f857e091ce5e9396137991f70 (progress documentation).
- NOT TESTED: compile, actual ESP-IDF handler allocation, device startup, browser rendering and runtime failure injection. Assistant did not run Actions/build/flash/OTA.
- User should build/install and verify System Overview → HTTP Router reports all declared routes registered, zero failures, and stable state. If degraded, the UI should retain the server where possible and expose the failed URI/error.
