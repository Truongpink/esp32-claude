# Change Control — Mandatory

## Before editing

1. Read this Golden Baseline and the relevant subsystem baseline.
2. Inspect current `main` HEAD and the exact current source.
3. Identify the smallest files and functions required.
4. Record impact on OTA, Wi-Fi, NVS/config, audio tasks, heap/PSRAM, watchdog, Web Admin and boot recovery.
5. State what is VERIFIED, BUILD VERIFIED and still unknown.

## Protected behavior

- Wi-Fi provisioning and station connectivity.
- Web Admin access and configuration.
- OTA upload, inactive-slot writing, validation and boot selection.
- Firmware version/build metadata and artifact naming.
- Gemini Live setup, audio uplink/downlink and PCM playback.
- XiaoZhi Opus pipeline and conversational button behavior.
- Existing NVS data and partition layout.

## Implementation rules

- Main branch only; no branches.
- Minimal change; no opportunistic refactors.
- Do not delete unknown code.
- Do not change upstream pin casually.
- Do not change GPIO, I²S rates, partition layout, NVS keys or versioning unless required and documented.
- New background tasks/scans must have bounded resources and explicit OTA exclusion.
- Never expose API keys or tokens in logs, responses or URLs rendered in UI.
- Preserve previous OTA slot and user configuration.
- Battery telemetry remains paused unless an existing signal is proven and user asks to resume.

## Verification and release

- Static/source checks are not builds.
- Build success is not hardware validation.
- Upload progress is not OTA success.
- OTA success requires post-reboot firmware/version/partition readback.
- Audio success requires actual microphone-to-speaker conversation and review of diagnostics.
- Report exact source SHA, firmware version, files changed, tests run/not run, OTA risk and unresolved issues.
- GitHub Actions/build/flash/OTA are manual by the user unless explicit permission is given.

## Commit policy

Commit only the files required by the task. Documentation-only changes must not touch firmware source, workflow, firmware-version.txt, partition or NVS schema.
