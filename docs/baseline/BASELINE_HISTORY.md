# Baseline History

## Important source/build milestones

| Milestone | Commit / run | Notes |
|---|---|---|
| XiaoZhi upstream pin | `4de00aed740595a8713b01f8332b9b2cf30685bc` | v2.6.0 base |
| Gemini reference build #52 | `5b7045071c30ac995703f7d6d4b55b7c530f4bf8` | User-designated Gemini reference |
| Gemini reference build #53 | `551cb4313367d89e853673606bc410154a45075f` | Same Gemini client blob as #52 |
| PSRAM correction reference | `fd603e606400972a1ee1cab3eab96d980981d244` | User-designated reference |
| OTA-first policy | `1414131fbbca81198da7cea0649b91c424ffb76a` | Reliability and recovery priority |
| Gemini oversized message fix | `36626b7901d577c3e8e5ddebc6bfcc40103f9964` | JSON envelope limit/diagnostics |
| Gemini header diagnostics | `74635a3cc3d963d03d5852ce1c29b1761028017c` | Diagnostic improvement |
| Gemini queue expansion | `d4001752cd8b379d6f4e09f3a0247a10e6fffe3b` | Queue/base64 capacity changes |
| BLE scan source | `55e90b62e4457b41aeb0a24b8a7147e23dc47f85`, `6d00dfd427804fede08c002aa2739eea61bde35a` | Not device-stable |
| PCM ring design doc | `128ce5e1b3b2ec1ce3e0e09da35df96959094265` | Documented PSRAM ring |
| PCM patch anchor hardening | `3dedb6c9e8a9dde353e160a9c880651a8608cf58` | Patch robustness |
| PCM patch argument fix | `1df1b1fcfe200ea3875e7003e545ec8fc05e5d33` | Corrected missing argument |
| PCM patch string escaping | `57db02071583a2410234a2c9ea735d9d13fd6740` | Final code-bearing source for firmware 15 |

## Firmware 15 workflow

- Run #53 / ID `46613235905`.
- Source commit: `57db02071583a2410234a2c9ea735d9d13fd6740`.
- Automatic version reservation commit: `3424758914a813127acbfadd0893cb4461343398`.
- Run result: success.
- ESP-IDF 6.1 build, application BIN, ZIP, Actions artifact and Release publish all succeeded.
- Artifact SHA-256: `3a07a0273d79b4ebaef24fa2b648d7a18f780c9726bfdcec0504b0dd8e2f3c16`.

This history is selective, not a complete dump of every commit. Use Git history for exhaustive archaeology and keep the table focused on behavior-changing milestones.
