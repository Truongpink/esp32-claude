# Known Issues and Open Verification

| Area | Issue / uncertainty | Impact | Status |
|---|---|---|---|
| BLE | Scan start denied by Host/Origin/CSRF validation; UI “Load failed” | BLE unavailable; scan feature previously associated with instability | Open, high |
| BLE coexistence | ESP stability with Wi-Fi/Web Admin/Gemini/OTA not established | Possible reboot or resource contention | Open, high |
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
