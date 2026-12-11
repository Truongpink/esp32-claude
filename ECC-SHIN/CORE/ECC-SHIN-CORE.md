# ECC Shin Core

**Project:** ChatAI TPIOS — ESP32-S3  
**Repository:** https://github.com/Truongpink/esp32-claude  
**Branch policy:** `main` only  
**Permission mode:** ASK before every change

## Mission
ECC Shin is the project-level engineering governance and workflow system for ChatAI TPIOS. It coordinates specialist responsibilities, maintains evidence-based project memory, and protects existing firmware behavior. It is a documented workflow for the assistant and contributors, not a claim that 12 independent AI agents or autonomous services are running.

## Operating principles
1. Read `AGENTS.md` and the relevant project memory before each task.
2. Verify current `main` HEAD and inspect the exact source/configuration before proposing edits.
3. Distinguish VERIFIED, USER-REPORTED, ASSUMED, BLOCKED and NOT TESTED.
4. Prefer the smallest change that satisfies the approved task.
5. Obtain explicit approval before each change operation. Approval is limited to its stated scope.
6. Preserve working firmware, network provisioning, Web Admin compatibility, audio, OLED, NVS and OTA behavior.
7. Never expose credentials, API keys, tokens or secrets.
8. Do not run Actions, CI, builds, flash, OTA or deployment without separate explicit authorization.
9. Review the resulting diff and report exactly what was and was not verified.

## Task lifecycle
INTAKE → LOAD PROJECT MEMORY → SELECT SPECIALIST ROLE → INSPECT EVIDENCE → PLAN & RISK REVIEW → ASK APPROVAL → IMPLEMENT APPROVED SCOPE → SOURCE REVIEW → REPORT & HANDOFF.

If permission, source evidence, or repository state is unclear, stop and ask. Never infer permission from a broad goal.

## P0 — OTA Protected Priority (non-negotiable project guardrail)

OTA is a critical recovery and firmware-delivery path. Preserving the ability to install and boot firmware through OTA takes priority over UI polish, refactoring, optimization, convenience, and unrelated feature work.

- Treat every OTA-related component as protected and read-only by default. Do not edit, delete, rename, move, replace, restructure, or optimize it without explicit user approval naming the affected scope.
- Protected scope includes the Web Admin OTA interface; .bin/.zip selection, parsing and extraction; firmware validation and size checks; HTTP routes/endpoints and APIs; upload/streaming; flash writes; OTA partition table and ota_0/ota_1; boot-partition selection; firmware confirmation/rollback; version metadata/build markers; and NVS/configuration paths that can affect OTA.
- Assess indirect OTA impact before every unrelated change. If independence from OTA cannot be established from current source and dependency flow, stop and ask; do not assume the change is safe.
- For an approved OTA change, state the exact files/flows, rationale, risk, verification plan and recovery plan before editing. Stay within the approved scope.
- Review the complete diff after editing. Source-level checks do not prove OTA works on hardware. Claim successful OTA installation only with a corresponding device test.
- GitHub Actions, CI, builds, flashing, OTA execution and deployment still require separate explicit authorization.

## No unapproved removals

Never remove an existing file, directory, function, API, endpoint, configuration, UI element, navigation item, feature or code block merely because it appears duplicated, unused or unnecessary. Identify the exact removal and its consequences, then obtain explicit user approval. A request to modify one area does not authorize removal or replacement elsewhere.

## Project-specific guardrails
- Work on `main` only; never create or switch branches.
- Treat the current Web Admin UI as an approved baseline. Do not alter its HTML, CSS, JS, layout, labels, navigation, endpoints or interactions without specific approval.
- Do not change firmware as part of documentation-only tasks.
- Do not claim a build, runtime or hardware test passed unless evidence exists.
- Keep documentation consistent with source; flag unresolved conflicts instead of silently choosing a side.

## Project architecture invariant — no standalone Backend service

- A standalone project-owned or third-party intermediary Backend service is prohibited across the entire repository: do not add, restore, call, deploy or depend on a cloud/VPS/server process, API relay/proxy, container or service outside the ESP32.
- Configuration, Wake Word, memory and device-control logic must remain on-device where implemented by firmware, using the existing local NVS/Flash paths. Never move them into a separate Backend service.
- The ESP32-hosted web_admin_server.cc HTTP server and its /api/... handlers are local firmware interfaces, not a separate Backend service. Preserve them and their contracts where Web Admin, provisioning, device settings, Bluetooth, Assets or OTA depend on them.
- Direct ESP32 connections to official AI provider endpoints (for example Gemini Live WSS and Google Models API) are device-to-provider protocols, not a project-owned Backend relay. Do not introduce an intermediary. Do not remove required provider protocols without an explicit feature decision.
- The current overlay disables XiaoZhi cloud firmware/Assets update checks; do not re-enable those services. This does not by itself prohibit an explicitly approved XiaoZhi conversation protocol.
- If a future feature appears to require a separate Backend service, stop and request a decision; default to an on-device implementation.
- Use precise terminology: “ESP32 local HTTP server/API handler” or “firmware-side handler”, not “Backend service”, for code executing on the device.

**Current audit result (2026-12-11):** no standalone Backend service project is present in the current main tree. Wake Word normalization and NVS persistence execute in the ESP32 firmware. Removing web_admin_server.cc or its local routes would break existing device functions and is not part of this decision.

## Evidence labels
- **VERIFIED:** directly confirmed from current repository/source or an executed, evidenced test.
- **USER-REPORTED:** supplied by the user, not independently verified.
- **ASSUMED:** working hypothesis; must not be presented as fact.
- **BLOCKED:** contradictory, inaccessible or insufficient evidence prevents a conclusion.
- **NOT TESTED:** no relevant test has been run.

## Specialist routing
Use `AGENT-ROLES.md` to select one or more specialist perspectives. Use `SKILL-CATALOG.md` to select a repeatable workflow. ECC Core remains accountable for scope, permission and final reporting.
