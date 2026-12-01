# Known Issues and Open Verification

| Area | Issue / uncertainty | Impact | Status |
|---|---|---|---|
| BLE | Scan start denied by Host/Origin/CSRF validation; UI “Load failed” | BLE unavailable; scan feature previously associated with instability | Open, high |
| BLE coexistence | ESP stability with Wi-Fi/Web Admin/Gemini/OTA not established | Possible reboot or resource contention | Open, high |
| BLE source integration | Previously recorded scanner exists only in the historical standalone firmware path, not the current XiaoZhi board overlay | Cannot safely restore by copying standalone code; NimBLE lifecycle/configuration and Wi-Fi coexistence need a board-specific design | Blocked, high |
| Wi-Fi station admin | Current STA Web Admin page calls provisioning `/scan`, `/submit`, `/exit` routes that are not registered by the STA server | Wi-Fi Manager controls are unavailable in station-mode admin until integrated with the pinned Wi-Fi component safely | Open, high |
| Microphone gain | Web Admin control and upstream patch now persist sensitivity level (1–10, default 5; level 5 = unity gain) and apply it to standard I2S PCM16 capture with saturation | Source updated; microphone noise/clipping and actual gain response need physical-board validation | Source updated, runtime pending |
| Device diagnostics | `/api/status` now exposes heap, PSRAM, uptime, reset code, chip and speaker-volume snapshots | Source implemented; device-side values still require user firmware validation | Source updated, runtime pending |
| Gemini playback | Earlier stutter, clipped/missing words, fast speech and queue-full bursts | Speech quality | Ring-buffer patch build-verified; detailed runtime metrics pending |
| Gemini reconnect | Bounded reconnect/session resumption not fully implemented per design docs | Long-session resilience | Open |
| Gemini credential | Long-lived API key stored in NVS and used in query parameter | Physical extraction risk | Bring-up only; token broker recommended |
| Microphone GPIO | GPIO4/5/6 mapping has conflicting upstream reports | Mic may not work on some board revisions | Provisional |
| OLED clock | Time jumps after Wi-Fi synchronization reported | Incorrect displayed time | Not confirmed fixed |
| Battery % | No verified telemetry path using current wiring | Cannot report accurate battery level | Explicitly paused |
| OTA v15 | CI build and packaging passed; device partition/runtime state not read back in this audit | Release/device state distinction | User says current commit runs; exact v15 OTA diagnostics pending |
| mDNS | README says chatai.local; older notes say chatai-tpios.local | Name resolution ambiguity | Verify actual advertised name |

## Triage rules

- Do not hide a known issue by changing the status label.
- Record reproduction conditions, source commit, firmware version and logs when available.
- Do not fix unrelated issues in the same change.
- For BLE or audio changes, assess OTA impact first.
