# ChatAI TPIOS — Technical Decisions

| Decision / constraint | Status | Rationale / evidence |
|---|---|---|
| Use standalone ESP-IDF firmware | VERIFIED (docs) | README identifies `firmware/standalone` and ESP-IDF 6.1 |
| Target ESP32-S3 | VERIFIED (docs) | README project target |
| Work on `main` only | VERIFIED (AGENTS.md) | Repository rule |
| Protect current Web Admin UI | VERIFIED (AGENTS.md) | Approved baseline; explicit approval required for UI changes |
| Keep API keys out of logs/source/browser status responses | VERIFIED (AGENTS.md/README) | Security requirement |
| Local Web Admin remains LAN-only | VERIFIED (README guidance) | HTTP and NVS encryption disabled per README |
| No Actions/build/flash/OTA without separate approval | VERIFIED (AGENTS.md) | Permission boundary |
| Physical partition table matches documented 16 MB dual-slot layout | NOT TESTED | README says board table not independently read back |

## Decision policy
Do not resolve contradictory documentation or change protocol/storage choices by assumption. Inspect source and configuration, document evidence, then ask for a decision when alternatives remain.

| Logical Assets A/B inside existing 8 MiB partition | IMPLEMENTED IN SOURCE; NOT TESTED | Keep partition table and application-only OTA unchanged; two 4 MiB slots, NVS active selector, checksum fallback, dedicated Web Admin upload |
| English MultiNet6 wake phrases | IMPLEMENTED IN SOURCE; NOT TESTED | ESP-SR 2.4.7 selects `mn6_en`; four Lily defaults remain packaged in `index.json`; a bounded editable NVS phrase list overrides them at boot and is registered dynamically with MultiNet |
| Separate Assets release artifact | IMPLEMENTED IN SOURCE; NOT TESTED | Build produces versioned Assets BIN separately from OTA ZIP; upload only through dedicated Assets route |

| Build-time Assets verifier | IMPLEMENTED IN SOURCE; NOT TESTED | Reject malformed or oversized generated Assets, missing English commands or absent `mn6_en` model metadata before release |

 
| Decision | Status | Rationale / evidence |
|---|---|---|
| Separate Assets HTTP reception from Flash erase/programming | IMPLEMENTED; USER-REPORTED DEVICE SUCCESS | Commit `c315af0129182acb389b88dfcb33663c47a6f2dc` stages the full request in PSRAM, then writes the inactive A/B slot using an internal-RAM staging buffer. User reports upload now works. Exact internal LWIP EIO origin remains unproven; see `docs/ASSETS_UPLOAD_TROUBLESHOOTING.md`. |
| Assets A/B safety invariants | PRESERVED IN FINAL FIX | Only inactive 4 MiB slot is written; checksum/index/model/wake-phrase validation precedes NVS active-slot switch. Physical 8 MiB partition, OTA handler/partitions and LongTermMemory region unchanged. |
| Assets upload verification claim | USER-REPORTED, NOT INDEPENDENTLY TESTED | User reports successful upload and wake/activation after installing the firmware. Assistant did not run Actions/build/flash/OTA or independently reproduce the hardware test. |


## Wake Word architecture — documented implementation baseline

| Decision | Status | Rationale / evidence |
|---|---|---|
| Use ESP-SR English MultiNet6 (`mn6_en`) for phrase wake | IMPLEMENTED IN SOURCE; USER-REPORTED DEVICE SUCCESS | Pinned XiaoZhi revision plus `scripts/apply_assets_ab_patch.py`; four Lily phrases are packaged into the Speech Assets index. User reports wake/activation works after installing firmware and Assets. |
| Keep wake model in separate Speech Assets image | IMPLEMENTED IN SOURCE | The app loads ESP-SR models from Assets; workflow publishes a separate Assets BIN, not inside the application-only OTA ZIP. |
| Preserve physical 8 MiB Assets partition and use logical 4 MiB A/B slots | IMPLEMENTED IN SOURCE; INVARIANT | Update only inactive slot; validate image/model/phrases before NVS active-slot switch; boot can fall back to the other valid slot. No partition-table change. |
| Persist master and editable phrase list in NVS | IMPLEMENTED IN SOURCE | Namespace `wake_word`; keys `enabled` and JSON `phrases`; legacy Lily boolean keys are synchronized for rollback; changes apply after restart. Up to 16 English phrases, 2–48 characters. |
| Keep real-time recognition separate from protocol/state transitions | UPSTREAM IMPLEMENTATION | AFE feeds CustomWakeWord; detector callback posts AudioService/Application events; application task handles the wake and enters the active protocol's listening path. |
| Wake recognition performance and long-duration reliability | NOT TESTED | No measured false-trigger/missed-trigger rate, range, latency, endurance or assistant-run hardware test is available. Preserve only the user's reported successful basic operation. |

Detailed workflow, commit history, deployment checklist and known limits: `docs/WAKE_WORD_IMPLEMENTATION.md`.


## Firmware-only build policy — 2026-12-10

| Decision | Status | Rationale / operating rule |
|---|---|---|
| Default GitHub Actions workflow builds firmware only | APPROVED; WORKFLOW UPDATED | The normal workflow publishes the application-only OTA BIN/ZIP. It does not require, verify, upload or release an Assets BIN. |
| Rebuild/release Speech Assets only when Assets payload changes | APPROVED POLICY | Generate and verify a new Assets BIN only when the MultiNet model, wake phrase/index content, packaged speech data, Assets image format/layout, or another actual Assets payload dependency changes. |
| Firmware-only source changes reuse installed Assets | APPROVED POLICY | UI, networking, Bluetooth, Gemini/XiaoZhi logic, OTA logic and other application code changes use the firmware-only workflow, provided the Assets loader/format contract remains compatible. |
| Assets compatibility contract changes | REQUIRES REVIEW | If firmware changes the Assets image format, loader, partition interpretation or validation contract, assess compatibility and explicitly run an Assets build/validation workflow when needed. |

The Assets A/B implementation, dedicated uploader, validation and safety invariants remain in source. They are not removed; only the default release pipeline's Assets packaging/publication steps are dormant. To build Assets again, deliberately restore a separate Assets build/release workflow when an approved Assets-content change requires it.


## No standalone Backend service — project-wide decision (2026-12-11)

- **DECISION:** ChatAI TPIOS must not use, add, restore, deploy or depend on a standalone Backend service, API relay/proxy, VPS/cloud application server, container or external service process owned by the project or acting as an intermediary.
- **ON-DEVICE:** Wake Word validation/normalization, configuration, memory and device-control logic stay in the ESP32 firmware and existing local NVS/Flash storage paths. Do not move these functions into a separate service.
- **TERMINOLOGY:** web_admin_server.cc and its /api/... handlers are the ESP32's local HTTP server, not an independent Backend service. Preserve these routes because the existing Web Admin and device features depend on them.
- **DIRECT PROVIDER CONNECTIONS:** Gemini Live WSS and Google Models API are direct device-to-provider connections, not a project Backend relay. Preserve required provider connectivity; do not add an intermediary proxy/backend.
- **XIAOZHI CLOUD UPDATE SERVICES:** current overlay disables XiaoZhi cloud firmware/Assets update checks. Do not restore those update services. This is separate from any explicitly approved XiaoZhi conversation protocol.
- **AUDIT RESULT (VERIFIED FROM CURRENT TREE/SOURCE):** no separately deployable Backend service project exists in main. The Wake Word normalization and NVS read-after-write logic are inside ESP32 firmware. Deleting the local HTTP server would remove Web Admin/API functionality and is explicitly out of scope.
- **FUTURE CHANGE CONTROL:** any request that appears to require a Backend service must stop for user decision; the default design is on-device. This decision applies to all modules, scripts, workflows and future features.
- **NOT TESTED:** no build/runtime test was run for this documentation/policy change.

## Dynamic Wake Word list — 2026-12-11

- **DECISION:** Manage phrase strings in NVS and register them with the existing English MultiNet6 model at boot. Do not rebuild Speech Assets for ordinary phrase add/edit/delete operations.
- **LIMITS:** UI/API accepts up to 16 English ASCII phrases of 2–48 characters (letters/digits separated by single spaces). This does not guarantee equal recognition quality for every phrase; hardware validation is required.
- **COMPATIBILITY:** devices without the NVS `phrases` key continue to use the four packaged Lily phrases and legacy per-phrase flags. The Assets validator accepts a non-Lily command list but still requires a valid English MultiNet config and `mn6_en` model.
- **UI:** Speech Assets uploader is grouped under OTA, but remains a distinct update path from firmware OTA. Existing `/api/assets` behavior and A/B safeguards are preserved. Gemini status-card markup is removed; manual wake action remains.
- **Verification:** source/JavaScript checks only; no build, Actions, flash, OTA or device test.


## Wake Word save gate — permit idle connected Gemini session (2026-12-11)

- **DECISION:** a Gemini WebSocket being connected is not sufficient evidence that the device is in an active conversation. Do not block local Wake Word NVS configuration solely because transport=connected.
- **IMPLEMENTED:** Wake Word POST blocks transport=connecting, setup=waiting, session=listening, or session=speaking; it permits the ready idle state transport=connected, setup=complete, session=active.
- **SAFETY:** retain ota_mutex and active-device-audio guards. OTA/Assets Flash operations and actual active audio turns remain excluded.
- **COMMIT:** fdf9d3d9fbd8d70ea6c5d09ac12a5320eaf550d8.
- **NOT TESTED:** build and ESP32 runtime/NVS persistence; see Project Progress and Issues Handoff.


## Wake Word canonicalization contract — 2026-12-11

- **DECISION:** the Web Admin and ESP32 must use equivalent canonicalization for duplicate detection: trim, collapse whitespace runs to one space, and lowercase English ASCII phrases.
- **RATIONALE:** server-side validation correctly normalizes before duplicate comparison. Browser logic that only trims/lowercases can misclassify a whitespace-variant Lily default as a custom phrase and submit a collision.
- **IMPLEMENTED:** Web Admin normalizes legacy GET data, removes duplicate canonical entries, validates canonical duplicates before POST, and preserves the last confirmed master-switch state on failed autosave. Commit `93a7fc72c159929147266d420b2a1e658bfcd4cc`.
- **PRESERVE:** server-side duplicate validation remains enabled; do not bypass it. The four Lily defaults and existing NVS schema remain unchanged.
- **NOT TESTED:** embedded browser, ESP32 runtime/NVS, firmware build or physical recognition.
