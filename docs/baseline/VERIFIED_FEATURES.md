# Verified Features Register

This register deliberately separates user-confirmed runtime behavior from CI/source evidence.

## User-confirmed or previously reported device behavior

| Feature | Evidence recorded | Classification / caveat |
|---|---|---|
| Wi-Fi setup/provisioning | User has used the device's Wi-Fi setup and station connection in prior bring-up | VERIFIED ON DEVICE (historical); retest after unrelated network changes |
| XiaoZhi voice conversation | User reported server online and voice chat listening/responding; BOOT starts conversation, reply returns to listening | VERIFIED ON DEVICE (historical baseline) |
| Web Admin local access | User has used the local device admin page and reported status/configuration interactions | VERIFIED ON DEVICE for access; individual routes are tracked separately |
| OTA | User previously installed multiple firmware versions and supplied running partition/build JSON | VERIFIED ON DEVICE (historical OTA); firmware 15 specific OTA state not independently read back in this audit |
| Firmware runtime identity | Device previously returned JSON including build marker, running partition, OTA target, capacity and installed filename | VERIFIED ON DEVICE (historical diagnostic path) |
| Gemini Live | User has reported Gemini hearing/responding in prior iterations; user now says current commit is running OK | User-confirmed project state, but the present ring-buffer implementation and long-duration quality are not independently evidenced by current logs in this audit |

## Build-verified

| Feature | Evidence |
|---|---|
| Firmware 15 source build | GitHub Actions run #53, run ID 46613235905, conclusion success |
| Pinned XiaoZhi preparation and overlay | Run #53 step completed successfully |
| ESP-IDF 6.1 ESP32-S3 compile | Run #53 step completed successfully |
| Application-only BIN and ZIP packaging | Run #53 package step completed successfully |
| Artifact upload and GitHub Release | Run #53 steps completed successfully |

## Implemented but not independently device-verified

- Gemini 2 MiB PSRAM PCM ring playback and diagnostics.
- Gemini model-list retrieval and Free Live model filtering.
- BLE scan API and browser controls.
- Exact BLE coexistence with Wi-Fi, Web Admin, Gemini and OTA.
- OLED time-zone/clock stability and all requested layout details.
- Mic gain control range/effect on the physical microphone.
- All current Web Admin API edge cases and CSRF/origin behavior.
- Automatic rollback/self-confirmation behavior for every power-loss scenario.

## Evidence rules

When new tests are performed, append date, firmware version, source SHA, observed result, and evidence (log/API/device observation). Never promote a feature to VERIFIED ON DEVICE from a source inspection or CI result alone.
