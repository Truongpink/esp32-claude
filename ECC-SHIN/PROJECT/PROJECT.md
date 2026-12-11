# ChatAI TPIOS — Project Memory

## Identity
- Name: ChatAI TPIOS
- Repository: https://github.com/Truongpink/esp32-claude
- Main branch: `main` only
- Target: ESP32-S3
- Firmware project: `firmware/standalone`
- Build system documented by repository: ESP-IDF 6.1

## Mission and scope
Independent ESP32-S3 firmware with native networking, audio I/O, OLED, local Web Admin, persistent settings and Gemini Live integration as described by current README. Preserve working behavior and avoid unrelated refactors.

## Mandatory working rules
See root `AGENTS.md` and `../CORE/ECC-SHIN-CORE.md`. ASK before changes; no new branches; no Actions/build/flash/OTA/deploy without separate permission. Web Admin UI is protected baseline.

## Architecture invariant
- No standalone Backend service is permitted anywhere in the project. All firmware-owned logic remains on the ESP32; configuration persists through existing local NVS/Flash mechanisms.
- The ESP32's own local HTTP server (web_admin_server.cc) is retained for Web Admin and device APIs; it is not a separate Backend service.
- Direct AI provider connections from the ESP32 are allowed where required by an explicitly approved feature; no project intermediary/relay/proxy may be introduced.
- See AGENTS.md and TECHNICAL-DECISIONS.md for the binding rule and audit result.

## Evidence status
- VERIFIED (repository docs): README describes direct Gemini Live over WSS/TLS and local Web Admin.
- VERIFIED (repository docs): firmware project path is `firmware/standalone`; target is ESP32-S3.
- VERIFIED (repository rules): branch `main` only and Web Admin UI protection.
- NOT TESTED: physical board behavior, full Gemini conversation and independently read-back partition table.
- Treat all device behavior not directly tested as NOT TESTED.

## Memory maintenance
Update this file only when project identity/scope changes. Put architecture in ARCHITECTURE, durable choices in TECHNICAL-DECISIONS, current progress in PROGRESS, and unresolved blockers in ISSUES-HANDOFF.
