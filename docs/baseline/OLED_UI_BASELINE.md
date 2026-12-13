# OLED UI Baseline

## Hardware/source configuration

- 128×64 SSD1306 profile, I²C address 0x3C.
- SDA GPIO41, SCL GPIO42.
- Display axes mirrored in board config.
- OLED driver is initialized by the ChatAI board overlay.

## Desired UI recorded from user

- Wi-Fi icon at left only when connected.
- Centered HH:MM:SS clock.
- Battery icon/percentage at right only if a valid battery signal exists.
- Bottom two-line solar/lunar calendar while idle; restore device status/conversation text when the device is active.
- Display the router-assigned IP instead of generic “wifi ok”.
- Show meaningful listening, waiting and speaking states.

## Flip-clock implementation

- Six digit labels use compact 13×18px layout boxes with the existing Noto Sans font. The glyph/tile presentation scales horizontally to 1.25× and vertically to 1.75× (448/256), keeping the six cells and HH / MM / SS group gaps within the 128px display width. Flip animation collapses/expands against the same 448 scale (0→896).
- This deliberately reuses the existing 1bpp Noto Sans font instead of linking the 30px 4bpp font asset, avoiding an approximately 1.46 MB font object that could consume OTA application-partition headroom.
- The 128×64 idle layout reserves 16px for the top status row, 32px for the six-digit clock row, and 8px each for two compact calendar lines (64px total). LVGL flex layout excludes hidden children, so the conversation panel is hidden while idle without changing its active-state layout. Calendar text uses 0.5× scaling.
- The SSD1306 is monochrome: flip tiles use a solid white fill with black digits; a true green tile cannot be produced on this hardware. The corner radius remains zero because the monochrome I1 LVGL software draw unit does not support the rounded-rectangle fill used by the earlier implementation.
- First calendar line: Gregorian date plus Vietnamese lunar day/month. A trailing `*` marks a leap lunar month.
- Second calendar line: Vietnamese weekday plus the lunar-year Can Chi name.
- Lunar conversion uses the Vietnam UTC+7 timezone and the standard new-moon / solar-longitude method, including leap-month detection.
- Existing one-second `MAIN_EVENT_CLOCK_TICK` calls `UpdateStatusBar()`; the OLED override updates the clock and calendar without creating another timer or task. Existing Wi-Fi/battery status icons, audio, buttons and OTA partition/update flow remain unchanged.
- SNTP initialization uses the ESP-IDF default auto-start configuration rather than setting `start=false` and making a second explicit start call.

## Build and device verification status — 2026-12-13

- Firmware 106 was successfully built and published by Actions run #144 from source commit `4db5ef7d032d73bd7d1adfe269ffedead7d78dd6`. Its source includes the corrected flip-clock geometry and monochrome tile radius.
- The user's latest Web Admin snapshot still reports firmware 102 running from `ota_1`. Firmware 102 was built earlier by run #140 from `6c31b4e4ff63a75ce01a285c83a2ddafb212b519`; that source predates the latest geometry and monochrome rendering corrections.
- This reconciles why the device can show no visible change from the latest OLED correction: the latest 106 image has not yet been confirmed installed. Building or publishing 106 does not update the device automatically.
- VERIFIED from source/workflow: the patch script is called before the build; the pinned upstream OLED setup/update anchors are unique; the ChatAI board instantiates `OledDisplay`; Kconfig enables the 128×64 profile; LVGL flex excludes hidden children; idle geometry is 16+32+8+8=64px; and the existing one-second event calls the display update method.
- BUILD VERIFIED: GitHub Actions run #144 completed successfully and published the 106 BIN/ZIP.
- NOT VERIFIED: physical OLED appearance, Vietnamese glyph rendering on the actual panel, clock correctness after real SNTP synchronization, or successful on-device OTA to firmware 106. These require the user's manual OTA and a post-reboot Web Admin check.

## Hardware constraints

Battery percentage/low-battery notification remains paused because there is no confirmed battery measurement signal. Do not add hardware or change the current power wiring for this UI work.
