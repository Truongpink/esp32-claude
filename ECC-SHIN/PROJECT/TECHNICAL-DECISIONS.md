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

 
| Decision | Status | Rationale / evidence |
|---|---|---|
| Separate Assets HTTP reception from Flash erase/programming | IMPLEMENTED; USER-REPORTED DEVICE SUCCESS | Commit `c315af0129182acb389b88dfcb33663c47a6f2dc` stages the full request in PSRAM, then writes the inactive A/B slot using an internal-RAM staging buffer. User reports upload now works. Exact internal LWIP EIO origin remains unproven; see `docs/ASSETS_UPLOAD_TROUBLESHOOTING.md`. |
| Assets A/B safety invariants | PRESERVED IN FINAL FIX | Only inactive 4 MiB slot is written; checksum/index/model/wake-phrase validation precedes NVS active-slot switch. Physical 8 MiB partition, OTA handler/partitions and LongTermMemory region unchanged. |
| Assets upload verification claim | USER-REPORTED, NOT INDEPENDENTLY TESTED | User reports successful upload and wake/activation after installing the firmware. Assistant did not run Actions/build/flash/OTA or independently reproduce the hardware test. |
