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
| English MultiNet6 wake phrases | IMPLEMENTED IN SOURCE; NOT TESTED | ESP-SR 2.4.7 configuration selects `mn6_en`; four phrase commands are packed into `index.json`; per-phrase flags stored in NVS |
| Separate Assets release artifact | IMPLEMENTED IN SOURCE; NOT TESTED | Build produces versioned Assets BIN separately from OTA ZIP; upload only through dedicated Assets route |

| Build-time Assets verifier | IMPLEMENTED IN SOURCE; NOT TESTED | Reject malformed or oversized generated Assets, missing English commands or absent `mn6_en` model metadata before release |
