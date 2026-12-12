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

## Known uncertainty

The user reported clock offset/jump after Wi-Fi time synchronization (examples: 22:00 becoming 05:00, 06:00 becoming 13:00). A complete fix has not been confirmed. Battery percentage/low-battery notification is paused due lack of a confirmed measurement signal and no additional hardware allowed.

Do not mark the requested final layout as fully implemented/verified unless current source and a device test prove each element.

## Flip-clock reference implementation — source updated 2026-12-13

- Reference: `IMG_0423.jpeg` in the repository. Layout uses six large digit cells grouped as HH / MM / SS, with a visible gap between groups.
- Clock labels now explicitly inherit the selected Noto Sans 14px font and scale it to a 30px-tall digit presentation. Horizontal scale is 1.5×; vertical full scale is 480/256. Flip animation now collapses/expands against that same 480 scale.
- This deliberately reuses the existing 1bpp Noto Sans font instead of linking the 30px 4bpp font asset, avoiding an approximately 1.46 MB font object that could consume OTA application-partition headroom.
- The 128×64 idle layout reserves 16px for the top status row, 30px for the six-digit clock, and 8px each for two compact calendar lines (62px total).
- First calendar line: Gregorian date plus Vietnamese lunar day/month. A trailing `*` marks a leap lunar month.
- Second calendar line: Vietnamese weekday plus the lunar-year Can Chi name.
- Lunar conversion uses the Vietnam UTC+7 timezone and the standard new-moon / solar-longitude method, including leap-month detection.
- Existing SNTP client, one-second status update path, Wi-Fi/battery status icons, audio, buttons, Web Admin and OTA code are not intentionally changed.

### Verification status

- VERIFIED: source patch and calendar helper are present on `main`; font scaling is explicit; display geometry sums to 62px; no additional display task, timer, Wi-Fi client or NTP client is introduced.
- VERIFIED (algorithm spot checks in a local calculation): 2024-02-10 → lunar 01/01/2024; 2025-07-25 → lunar 01/06/2025 leap month; 2025-08-23 → lunar 01/07/2025.
- NOT TESTED: ESP-IDF compile, firmware image size, physical OLED appearance, Vietnamese glyph rendering after scaling, and actual on-device leap-month display. GitHub Actions/build/flash were not run.
